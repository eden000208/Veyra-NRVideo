// SPDX-License-Identifier: GPL-3.0-only
#include "GameSubOverlayHost.h"

#include "veyra/Log.h"

#include <QDir>
#include <QRect>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSizeF>
#include <QTimer>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <utility>

namespace veyra::ui {
namespace {

constexpr wchar_t kOverlayClass[] = L"VeyraGameSubHudOverlay";
constexpr int kRenderIntervalMs = 16;

LRESULT CALLBACK overlayProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

} // namespace

struct GameSubOverlayHost::Impl {
    explicit Impl(GameSubOverlayHost* ownerPtr) : owner(ownerPtr) {}

    GameSubOverlayHost* owner = nullptr;
    HWND parent = nullptr;
    HWND hwnd = nullptr;
    QUrl source;
    QVariantMap state;
    bool active = false;
    bool loaded = false;
    bool failed = false;
    bool failureReported = false;
    bool targetReady = false;
    bool visible = false;
    bool deviceFailureLogged = false;
    bool needsReinit = false;
    QSize physicalSize;
    QSizeF logicalSize;
    double pixelRatio = 1.0;

    QTimer coalesce;
    std::unique_ptr<QQmlEngine> engine;
    std::unique_ptr<QQuickRenderControl> control;
    std::unique_ptr<QQuickWindow> window;
    std::unique_ptr<QQuickItem> item;
    QImage painting;

    std::unique_ptr<QRhiTexture> texture;
    std::unique_ptr<QRhiRenderBuffer> depthStencil;
    std::unique_ptr<QRhiRenderPassDescriptor> renderPass;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    QRhiReadbackResult readback;

    HBITMAP dib = nullptr;
    void* dibBits = nullptr;
    HDC memoryDc = nullptr;
    int dibWidth = 0;
    int dibHeight = 0;

    void reportFailure(const QString& message) {
        failed = true;
        loaded = false;
        visible = false;
        hideWindow();
        if (failureReported) return;
        failureReported = true;
        veyra::log::error("gamesub-hud", std::format("HUD unavailable: {}", message.toStdString()));
        emit owner->loadFailed(message);
    }

    void hideWindow() {
        visible = false;
        if (hwnd && IsWindow(hwnd)) ShowWindow(hwnd, SW_HIDE);
    }

    void scheduleRender() {
        if (!active || failed || !loaded || !hwnd) return;
        if (!coalesce.isActive()) coalesce.start();
    }

    void clearTarget() {
        if (window) window->setRenderTarget(QQuickRenderTarget());
        target.reset();
        renderPass.reset();
        depthStencil.reset();
        texture.reset();
        painting = QImage();
        targetReady = false;
    }

    void teardownScene() {
        coalesce.stop();
        if (control) control->disconnect();
        if (window) window->disconnect();
        clearTarget();
        if (control && window) control->invalidate();
        item.reset();
        window.reset();
        control.reset();
        engine.reset();
        physicalSize = {};
        logicalSize = {};
        pixelRatio = 1.0;
        targetReady = false;
        visible = false;
        loaded = false;
    }

    bool initScene() {
        teardownScene();
        failed = false;
        failureReported = false;
        if (source.isEmpty()) {
            reportFailure(QStringLiteral("HUD QML source is missing"));
            return false;
        }
        engine = std::make_unique<QQmlEngine>();
        control = std::make_unique<QQuickRenderControl>();
        window = std::make_unique<QQuickWindow>(control.get());
        window->setColor(Qt::transparent);
        QQmlComponent component(engine.get(), source, QQmlComponent::PreferSynchronous);
        std::unique_ptr<QObject> object(component.create());
        auto* root = qobject_cast<QQuickItem*>(object.get());
        if (!root || root->property("hudApiVersion").toInt() != 1
            || !root->property("hasContent").isValid() || !root->property("hudState").isValid()) {
            const QString detail = component.isError()
                ? component.errorString()
                : (!root ? QStringLiteral("root object is not a QQuickItem")
                         : QStringLiteral("HUD API version or hudState/hasContent mismatch"));
            reportFailure(detail.trimmed().isEmpty() ? QStringLiteral("HUD contract mismatch") : detail.trimmed());
            item.reset();
            window.reset();
            control.reset();
            engine.reset();
            return false;
        }
        item.reset(static_cast<QQuickItem*>(object.release()));
        item->setParentItem(window->contentItem());
        QObject::connect(control.get(), &QQuickRenderControl::sceneChanged, control.get(), [this] {
            if (active && loaded && !failed) scheduleRender();
        });
        QObject::connect(control.get(), &QQuickRenderControl::renderRequested, control.get(), [this] {
            if (active && loaded && !failed) scheduleRender();
        });
        QObject::connect(window.get(), &QQuickWindow::sceneGraphInvalidated, window.get(), [this] {
            veyra::log::warn("gamesub-hud", "offscreen HUD scene graph invalidated; scheduling recovery");
            clearTarget();
            physicalSize = {};
            logicalSize = {};
            needsReinit = true;
            if (active && !failed && !coalesce.isActive()) coalesce.start();
        });
        QObject::connect(window.get(), &QQuickWindow::sceneGraphError, window.get(),
                         [this](QQuickWindow::SceneGraphError, const QString& message) {
            reportFailure(message);
        });
        const bool software = window->rendererInterface()
            && window->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
        if (!software && !control->initialize()) {
            reportFailure(QStringLiteral("QQuickRenderControl::initialize failed"));
            item.reset();
            window.reset();
            control.reset();
            engine.reset();
            return false;
        }
        if (failed) return false;
        loaded = true;
        item->setProperty("hudState", state);
        return true;
    }

    bool resizeCanvas() {
        if (!hwnd || !IsWindow(hwnd) || !parent || !IsWindow(parent) || !item || !window) return false;
        // Size the overlay from the parent video window, not from this child
        // window itself: the child is created 1x1 and its own client rect
        // would pin the canvas at 1x1 forever.
        RECT client{};
        GetClientRect(parent, &client);
        const int width = std::max(1L, client.right);
        const int height = std::max(1L, client.bottom);
        const double dpi = double(GetDpiForWindow(hwnd));
        const double ratio = dpi > 0.0 ? dpi / 96.0 : 1.0;
        if (physicalSize.width() == width && physicalSize.height() == height
            && std::abs(pixelRatio - ratio) < 0.001 && targetReady) {
            return true;
        }
        SetWindowPos(hwnd, HWND_TOP, 0, 0, width, height, SWP_NOACTIVATE);
        physicalSize = QSize(width, height);
        pixelRatio = ratio;
        logicalSize = QSizeF(width / ratio, height / ratio);
        window->setGeometry(QRect(QPoint(), QSize(std::max(1, qRound(logicalSize.width())),
                                                  std::max(1, qRound(logicalSize.height())))));
        item->setSize(logicalSize);

        clearTarget();
        if (auto* rhi = control->rhi()) {
            if (rhi->isDeviceLost()) return false;
            texture.reset(rhi->newTexture(QRhiTexture::RGBA8, physicalSize, 1,
                QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
            if (!texture || !texture->create()) return false;
            depthStencil.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, physicalSize));
            if (!depthStencil || !depthStencil->create()) return false;
            target.reset(rhi->newTextureRenderTarget(
                QRhiTextureRenderTargetDescription(QRhiColorAttachment(texture.get()), depthStencil.get())));
            if (!target) return false;
            renderPass.reset(target->newCompatibleRenderPassDescriptor());
            if (!renderPass) return false;
            target->setRenderPassDescriptor(renderPass.get());
            if (!target->create()) return false;
            auto renderTarget = QQuickRenderTarget::fromRhiRenderTarget(target.get());
            renderTarget.setDevicePixelRatio(ratio);
            window->setRenderTarget(renderTarget);
        } else {
            painting = QImage(physicalSize, QImage::Format_RGBA8888_Premultiplied);
            if (painting.isNull()) return false;
            painting.setDevicePixelRatio(ratio);
            painting.fill(Qt::transparent);
            auto renderTarget = QQuickRenderTarget::fromPaintDevice(&painting);
            renderTarget.setDevicePixelRatio(ratio);
            window->setRenderTarget(renderTarget);
        }
        targetReady = true;
        return true;
    }

    bool ensureDib(int width, int height) {
        if (dib && dibWidth == width && dibHeight == height && memoryDc) return true;
        if (dib) {
            DeleteObject(dib);
            dib = nullptr;
            dibBits = nullptr;
        }
        if (!memoryDc) memoryDc = CreateCompatibleDC(nullptr);
        if (!memoryDc) return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;   // top-down, same order as QImage
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dib = CreateDIBSection(memoryDc, &info, DIB_RGB_COLORS, &dibBits, nullptr, 0);
        if (!dib || !dibBits) {
            if (dib) DeleteObject(dib);
            dib = nullptr;
            dibBits = nullptr;
            return false;
        }
        dibWidth = width;
        dibHeight = height;
        return true;
    }

    void present(const QImage& image) {
        if (!item || !item->property("hasContent").toBool()) {
            hideWindow();
            return;
        }
        if (image.isNull() || image.width() != physicalSize.width()
            || image.height() != physicalSize.height()) {
            hideWindow();
            return;
        }
        if (!ensureDib(physicalSize.width(), physicalSize.height())) {
            hideWindow();
            return;
        }
        const QImage bgra = image.format() == QImage::Format_ARGB32_Premultiplied
            ? image : image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (bgra.isNull()) {
            hideWindow();
            return;
        }
        const int row = physicalSize.width() * 4;
        for (int y = 0; y < physicalSize.height(); ++y) {
            std::memcpy(static_cast<unsigned char*>(dibBits) + size_t(y) * size_t(row),
                        bgra.constScanLine(y), size_t(row));
        }
        HDC screen = GetDC(nullptr);
        if (!screen) {
            hideWindow();
            return;
        }
        const HGDIOBJ previous = SelectObject(memoryDc, dib);
        SIZE size{physicalSize.width(), physicalSize.height()};
        POINT source{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        const bool ok = UpdateLayeredWindow(hwnd, screen, nullptr, &size, memoryDc, &source, 0,
                                            &blend, ULW_ALPHA) != FALSE;
        SelectObject(memoryDc, previous);
        ReleaseDC(nullptr, screen);
        if (!ok) {
            if (!deviceFailureLogged) {
                deviceFailureLogged = true;
                veyra::log::error("gamesub-hud", std::format("UpdateLayeredWindow failed error={}", GetLastError()));
            }
            hideWindow();
            return;
        }
        if (!visible) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
        }
    }

    void render() {
        if (!active || failed || !loaded || !hwnd || !IsWindow(hwnd)) {
            hideWindow();
            return;
        }
        if (needsReinit) {
            needsReinit = false;
            teardownScene();
            if (!initScene()) return;
            needsReinit = false;
        }
        // Re-check the canvas size on every render: resizeCanvas() is a
        // no-op when the size is unchanged, and this follows video-window
        // resizes (e.g. fullscreen) that a one-time sizing would miss.
        if (!resizeCanvas()) {
            hideWindow();
            return;
        }
        if (!item) {
            hideWindow();
            return;
        }
        // QML is the authority on whether anything should be on screen: no
        // caption, lyrics or police card means no layered window at all.
        if (!item->property("hasContent").toBool()) {
            hideWindow();
            return;
        }
        control->polishItems();
        auto* rhi = control->rhi();
        if (!rhi) {
            // Software Qt Quick paints into the QImage supplied as render target.
            control->sync();
            control->render();
            present(painting);
            return;
        }
        if (rhi->isDeviceLost()) {
            reportFailure(QStringLiteral("Qt Quick render device lost"));
            return;
        }
        // QQuickRenderControl::beginFrame() returns void in Qt 6; there is
        // no success value to test. A lost device is caught above/below.
        control->beginFrame();
        if (!rhi->isRecordingFrame() || !control->commandBuffer()) return;
        control->sync();
        control->render();
        readback.data.clear();
        auto* updates = rhi->nextResourceUpdateBatch();
        updates->readBackTexture(QRhiReadbackDescription(texture.get()), &readback);
        control->commandBuffer()->resourceUpdate(updates);
        control->endFrame();
        if (readback.pixelSize != physicalSize
            || readback.data.size() != qsizetype(physicalSize.width()) * physicalSize.height() * 4) {
            return;
        }
        QImage image(physicalSize, QImage::Format_RGBA8888_Premultiplied);
        if (image.isNull()) return;
        const int row = physicalSize.width() * 4;
        const bool flip = rhi->isYUpInFramebuffer();
        for (int y = 0; y < physicalSize.height(); ++y) {
            const int sourceRow = flip ? physicalSize.height() - 1 - y : y;
            std::memcpy(image.scanLine(y), readback.data.constData() + qsizetype(sourceRow) * row, size_t(row));
        }
        image.setDevicePixelRatio(pixelRatio);
        present(image);
    }
};

GameSubOverlayHost::GameSubOverlayHost(QObject* parent)
    : QObject(parent), d_(std::make_unique<Impl>(this)) {
    d_->coalesce.setSingleShot(true);
    d_->coalesce.setTimerType(Qt::PreciseTimer);
    d_->coalesce.setInterval(kRenderIntervalMs);
    connect(&d_->coalesce, &QTimer::timeout, this, [this] { d_->render(); });
}

GameSubOverlayHost::~GameSubOverlayHost() {
    d_->coalesce.stop();
    d_->teardownScene();
    if (d_->dib) DeleteObject(d_->dib);
    if (d_->memoryDc) DeleteDC(d_->memoryDc);
    if (d_->hwnd && IsWindow(d_->hwnd)) DestroyWindow(d_->hwnd);
}

bool GameSubOverlayHost::attach(HWND parent) {
    if (d_->hwnd && IsWindow(d_->hwnd)) return true;
    if (!parent || !IsWindow(parent)) return false;
    WNDCLASSW cls{};
    cls.lpfnWndProc = overlayProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = kOverlayClass;
    RegisterClassW(&cls);
    d_->parent = parent;
    d_->hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                               kOverlayClass, L"", WS_CHILD, 0, 0, 1, 1, parent, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    if (!d_->hwnd) {
        veyra::log::error("gamesub-hud", std::format("layered HUD window creation failed error={}", GetLastError()));
        return false;
    }
    return true;
}

void GameSubOverlayHost::detach() {
    d_->hideWindow();
    if (d_->hwnd && IsWindow(d_->hwnd)) DestroyWindow(d_->hwnd);
    d_->hwnd = nullptr;
    d_->parent = nullptr;
}

bool GameSubOverlayHost::setSource(const QUrl& source) {
    if (source == d_->source && d_->loaded && !d_->failed) return true;
    d_->coalesce.stop();
    d_->source = source;
    const bool ok = d_->initScene();
    if (ok) {
        d_->item->setProperty("hudState", d_->state);
        if (d_->active) d_->scheduleRender();
    }
    return ok;
}

void GameSubOverlayHost::setState(const QVariantMap& state) {
    const bool nextActive = state.value(QStringLiteral("active")).toBool();
    if (d_->state == state && d_->active == nextActive) return;
    d_->state = state;
    d_->active = nextActive;
    if (d_->item) d_->item->setProperty("hudState", d_->state);
    if (!nextActive) {
        d_->hideWindow();
        return;
    }
    if (d_->failed) return;
    d_->scheduleRender();
}

void GameSubOverlayHost::setActive(bool active) {
    if (d_->active == active) {
        if (!active) d_->hideWindow();
        return;
    }
    d_->active = active;
    if (!active) {
        QVariantMap cleared = d_->state;
        cleared[QStringLiteral("active")] = false;
        cleared[QStringLiteral("caption")] = QVariantMap{};
        cleared[QStringLiteral("music")] = QVariantMap{};
        cleared[QStringLiteral("policeStatus")] = QVariantMap{};
        d_->state = cleared;
        if (d_->item) d_->item->setProperty("hudState", d_->state);
        d_->hideWindow();
        return;
    }
    if (d_->failed) return;
    d_->scheduleRender();
}

bool GameSubOverlayHost::loaded() const { return d_->loaded; }
bool GameSubOverlayHost::failed() const { return d_->failed; }
HWND GameSubOverlayHost::window() const { return d_->hwnd; }

} // namespace veyra::ui
