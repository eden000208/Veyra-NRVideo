// QML bridge: GameSub (radio/podcast/NPC/lyrics/police) responsibilities.
//
// The recognition backend is the 2.2.5 worker protocol. Display on this 2.2.0
// branch is a radio-only layered HUD: qml/Veyra/overlay/Hud.qml (or the
// external GameSub/ui copy) is rendered offscreen through
// GameSubOverlayHost and shown with UpdateLayeredWindow. The original GDI
// caption layer is kept as a fallback for a HUD that cannot load.
#include "../QmlPlayerBridge_p.h"
#include "../GameSubController.h"
#include "../GameSubPaths.h"
#include "../GameSubSubtitlePolicy.h"

#include <QCoreApplication>
#include <QDir>

#include <algorithm>
#include <format>

namespace veyra::ui {
namespace {
QString gameSubCaptionKind(GameSubSource source) {
    switch (source) {
    case GameSubSource::Radio: return QStringLiteral("radio");
    case GameSubSource::Podcast: return QStringLiteral("podcast");
    case GameSubSource::Police: return QStringLiteral("police");
    case GameSubSource::Npc: return QStringLiteral("npc");
    default: return {};
    }
}

QString gameSubMusicPosition(int index) {
    static constexpr const char* positions[] = {"right", "left", "top", "bottom"};
    return QString::fromLatin1(positions[std::clamp(index, 0, 3)]);
}

QString gameSubCaptionPosition(GameSubPosition position) {
    switch (position) {
    case GameSubPosition::Top: return QStringLiteral("top");
    case GameSubPosition::AboveOfficial: return QStringLiteral("aboveOfficial");
    default: return QStringLiteral("belowOfficial");
    }
}
} // namespace

bool QmlPlayerBridge::gameSubEnabled() const { return gameSub_->enabled(); }
QString QmlPlayerBridge::gameSubStatus() const { return gameSub_->statusText(); }

QVariantMap QmlPlayerBridge::gameSubCaption() const {
    const auto& s = impl_->snapshot;
    const bool active = gameSubEnabled() && gameSubPlaybackAllowed(s.running, s.image, s.failed,
        impl_->openingSource, s.transport == engine::TransportState::Playing);
    return {{"visible", active}, {"original", active ? gameSub_->sourceText() : QString{}},
            {"translation", active ? gameSub_->translatedText() : QString{}},
            {"source", active ? gameSubCaptionKind(gameSub_->captionSource()) : QString{}},
            {"audioId", active ? gameSub_->audioId() : QString{}},
            {"channels", active ? gameSub_->channelCaptions() : QVariantList{}}};
}

QVariantMap QmlPlayerBridge::gameSubMusic() const {
    const auto& s = impl_->snapshot;
    const bool active = gameSubEnabled() && gameSubPlaybackAllowed(s.running, s.image, s.failed,
        impl_->openingSource, s.transport == engine::TransportState::Playing);
    return active ? gameSub_->music() : QVariantMap{};
}

QVariantMap QmlPlayerBridge::gameSubPolice() const {
    const auto& s = impl_->snapshot;
    const bool active = gameSubEnabled() && gameSubPlaybackAllowed(s.running, s.image, s.failed,
        impl_->openingSource, s.transport == engine::TransportState::Playing);
    return active ? gameSub_->police() : QVariantMap{};
}

QUrl QmlPlayerBridge::gameSubHudSource() const {
    auto& i = *impl_;
    if (!i.gameSubHudSourceChecked) {
        const auto player = QDir(QCoreApplication::applicationDirPath()).filesystemPath();
        auto file = findGameSubHud(gameSubRoot(player));
        if (file.empty()) file = findGameSubHud(player / L"GameSub");
        if (file.empty()) {
            // Source/install fallback shipped with the player; the updater keeps
            // its own copy in <portableRoot>/GameSub/ui/Hud.qml.
            const auto fallback = player / L"qml" / L"Veyra" / L"overlay" / L"Hud.qml";
            std::error_code error;
            if (std::filesystem::is_regular_file(fallback, error)) file = fallback;
        }
        i.cachedGameSubHudSource = file.empty() ? QUrl{}
            : QUrl::fromLocalFile(QString::fromStdWString(file.wstring()));
        i.gameSubHudSourceChecked = true;
    }
    return i.cachedGameSubHudSource;
}

QVariantMap QmlPlayerBridge::videoOverlayLayout(double width, double height, double pixelRatio) const {
    const auto& s = impl_->snapshot;
    const auto projected = makeVideoOverlayLayout(impl_->engine.previewView(), float(width), float(height),
        float(s.metrics.resolution.output.width), float(s.metrics.resolution.output.height), float(pixelRatio),
        float(impl_->subBottomInset), impl_->gameSubAppearance());
    const auto& v = projected.video;
    const auto& b = projected.caption;
    return {{"videoRect", QRectF(v[0], v[1], v[2], v[3])},
            {"captionRect", QRectF(b.left, b.top, std::max(0.f, b.right - b.left), std::max(0.f, b.bottom - b.top))},
            {"fontPx", b.fontPx}};
}

QVariantMap QmlPlayerBridge::gameSubHudState(bool active) const {
    const auto& i = *impl_;
    RECT client{};
    GetClientRect(i.videoWindow, &client);
    const double dpi = double(GetDpiForWindow(i.videoWindow));
    const double ratio = dpi > 0.0 ? dpi / 96.0 : 1.0;
    const double width = std::max(1.0, double(client.right) / ratio);
    const double height = std::max(1.0, double(client.bottom) / ratio);
    const auto appearance = i.gameSubAppearance();
    const auto police = active ? gameSubPolice() : QVariantMap{};
    const int policePosition = std::clamp(i.prefInt("gameSubPolicePosition", 0), 0, 1);
    const int musicPosition = std::clamp(i.prefInt("gameSubLyricsPosition", 0), 0, 3);
    QVariantMap state;
    state[QStringLiteral("active")] = active;
    state[QStringLiteral("caption")] = active ? gameSubCaption() : QVariantMap{};
    state[QStringLiteral("music")] = active ? gameSubMusic() : QVariantMap{};
    state[QStringLiteral("policeStatus")] = police.value(QStringLiteral("status"));
    state[QStringLiteral("policeEnabled")] = i.prefBool("gameSubPoliceEnabled", true);
    state[QStringLiteral("policeDisplayMode")] = std::max(0, i.prefInt("gameSubPoliceDisplayMode", 1));
    state[QStringLiteral("policePosition")] =
        policePosition == 1 ? QStringLiteral("bottomRight") : QStringLiteral("topLeft");
    state[QStringLiteral("timeSeconds")] = police.value(QStringLiteral("timeSeconds"), 0.0);
    state[QStringLiteral("radioEnabled")] = i.prefBool("gameSubRadioEnabled", true);
    state[QStringLiteral("npcEnabled")] = i.prefBool("gameSubNpcEnabled", true);
    state[QStringLiteral("musicSize")] = std::clamp(i.prefInt("gameSubLyricsSize", 1), 0, 2);
    state[QStringLiteral("musicEnabled")] = i.prefBool("gameSubLyricsEnabled", true);
    state[QStringLiteral("musicPosition")] = gameSubMusicPosition(musicPosition);
    state[QStringLiteral("displayMode")] = gameSubDisplayMode();
    state[QStringLiteral("size")] = appearance.size;
    state[QStringLiteral("position")] = gameSubCaptionPosition(appearance.position);
    state[QStringLiteral("reducedMotion")] = reducedMotion();
    state[QStringLiteral("layout")] = videoOverlayLayout(width, height, ratio);
    state[QStringLiteral("pixelRatio")] = ratio;
    state[QStringLiteral("bottomInset")] = i.subBottomInset;
    state[QStringLiteral("viewportWidth")] = width;
    state[QStringLiteral("viewportHeight")] = height;
    return state;
}

QString QmlPlayerBridge::gameSubDatabaseName() const { return gameSub_->databaseName(); }
QString QmlPlayerBridge::gameSubDirectory() const { return gameSub_->directory(); }
bool QmlPlayerBridge::openGameSubDirectory() const {
    const QString path = gameSub_->directory();
    if (path.isEmpty()) return false;
    QDir().mkpath(path);
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

int QmlPlayerBridge::gameSubOffsetMs() const {
    return clampGameSubOffsetMs(impl_->prefInt("gameSubOffsetMs", 0));
}
void QmlPlayerBridge::setGameSubOffsetMs(int offsetMs) {
    setPreference(QStringLiteral("gameSubOffsetMs"), clampGameSubOffsetMs(offsetMs));
}
int QmlPlayerBridge::gameSubDisplayMode() const {
    return static_cast<int>(validatedGameSubDisplayMode(impl_->prefInt("gameSubDisplayMode", 0)));
}
void QmlPlayerBridge::setGameSubDisplayMode(int mode) {
    setPreference(QStringLiteral("gameSubDisplayMode"),
                  static_cast<int>(validatedGameSubDisplayMode(mode)));
}
int QmlPlayerBridge::gameSubNpcMode() const { return impl_->prefInt("gameSubNpcMode", 1) == 1 ? 1 : 0; }
void QmlPlayerBridge::setGameSubNpcMode(int mode) {
    setPreference(QStringLiteral("gameSubNpcMode"), mode == 1 ? 1 : 0);
}

void QmlPlayerBridge::setGameSubEnabled(bool enabled) {
    auto& i = *impl_;
    if (enabled) {
        i.gameSubHudSourceChecked = false;
        // A HUD that failed to load is retried only when the user turns the
        // feature back on; a failed host must never be reused.
        if (i.gameSubHudFailed) i.gameSubHud.reset();
        i.gameSubHudFailed = false;
    } else if (i.gameSubHud) {
        i.gameSubHud->setActive(false);
    }
    if (!setPreference(QStringLiteral("gameSubEnabled"), enabled)) return;
    // A worker failure disables recognition while the saved choice stays on.
    // Turning it on again must retry even when the preference did not change.
    if (enabled != gameSubEnabled()) applyPreference(QStringLiteral("gameSubEnabled"));
}

void QmlPlayerBridge::suspendGameSub() {
    if (gameSubEnabled()) gameSub_->setPlaybackActive(false, impl_->snapshot.sessionId);
    // Pause/stop/seek/source change: hide the HUD immediately instead of
    // waiting for the next tick to notice that playback stopped.
    if (impl_->gameSubHud) {
        QVariantMap inactive;
        inactive[QStringLiteral("active")] = false;
        impl_->gameSubHud->setState(inactive);
        impl_->gameSubHud->setActive(false);
    }
}

bool QmlPlayerBridge::ensureGameSubHud() {
    auto& i = *impl_;
    if (i.gameSubHudFailed) return false;
    if (i.gameSubHud) return true;
    const QUrl source = gameSubHudSource();
    auto host = std::make_unique<GameSubOverlayHost>();
    connect(host.get(), &GameSubOverlayHost::loadFailed, this, [this](const QString& message) {
        auto& i = *impl_;
        if (i.gameSubHudFailed) return;
        i.gameSubHudFailed = true;
        emit notice(tr("游戏字幕 HUD 加载失败，已退回基础字幕层：%1").arg(message), true);
    });
    if (!host->attach(i.videoWindow) || !host->setSource(source)) {
        if (!i.gameSubHudFailed) {
            i.gameSubHudFailed = true;
            emit notice(tr("游戏字幕 HUD 加载失败，已退回基础字幕层：%1").arg(
                source.isEmpty() ? QStringLiteral("Hud.qml not found") : QStringLiteral("attach failed")), true);
        }
        return false;
    }
    i.gameSubHud = std::move(host);
    return true;
}

void QmlPlayerBridge::drawGameSubOverlay() {
    auto& i = *impl_;
    if (!i.videoWindow || !IsWindow(i.videoWindow)) return;
    if (!gameSubEnabled()) {
        if (i.gameSubHud) i.gameSubHud->setActive(false);
        if (i.gameSubOverlay && i.gameSubOverlaySignature != QLatin1String("hidden")) {
            i.gameSubOverlaySignature = QStringLiteral("hidden");
            updateSubtitleOverlay(i.gameSubOverlay, {}, SubtitleView{});
        }
        return;
    }
    // HUD is the primary path. A failed load falls back to the original GDI
    // caption layer (kept below) instead of leaving the player with no text.
    if (!ensureGameSubHud()) {
        drawGameSubCaptionFallback();
        return;
    }
    // A working HUD replaces the fallback. Clear the GDI window once.
    if (i.gameSubOverlay && IsWindow(i.gameSubOverlay)
        && i.gameSubOverlaySignature != QLatin1String("hidden")) {
        i.gameSubOverlaySignature = QStringLiteral("hidden");
        updateSubtitleOverlay(i.gameSubOverlay, {}, SubtitleView{});
    }
    const auto& s = i.snapshot;
    const HWND rootWindow = GetAncestor(i.videoWindow, GA_ROOT);
    const bool windowVisible = IsWindowVisible(i.videoWindow)
        && !(rootWindow && IsIconic(rootWindow));
    const bool active = gameSubPlaybackAllowed(s.running, s.image, s.failed, i.openingSource,
                                                s.transport == engine::TransportState::Playing)
        && windowVisible;
    if (!active) {
        QVariantMap inactive;
        inactive[QStringLiteral("active")] = false;
        i.gameSubHud->setState(inactive);
        i.gameSubHud->setActive(false);
        return;
    }
    i.gameSubHud->setState(gameSubHudState(true));
    i.gameSubHud->setActive(true);
}

void QmlPlayerBridge::drawGameSubCaptionFallback() {
    auto& i = *impl_;
    if (!i.videoWindow || !IsWindow(i.videoWindow)) return;
    if (!gameSubEnabled()) {
        if (i.gameSubOverlay && i.gameSubOverlaySignature != QLatin1String("hidden")) {
            i.gameSubOverlaySignature = QStringLiteral("hidden");
            updateSubtitleOverlay(i.gameSubOverlay, {}, SubtitleView{});
        }
        return;
    }
    if (!i.gameSubOverlay) {
        if (i.gameSubOverlayFailed) return;
        ensureGdiplus();
        i.gameSubOverlay = createSubtitleOverlay(i.videoWindow);
        const DWORD error = i.gameSubOverlay ? 0 : GetLastError();
        veyra::log::info("gamesub", std::format("overlay created ok={} err={}",
                                                 i.gameSubOverlay != nullptr, error));
        if (!i.gameSubOverlay) { i.gameSubOverlayFailed = true; return; }
    }
    RECT client{};
    GetClientRect(i.videoWindow, &client);
    RECT current{};
    GetClientRect(i.gameSubOverlay, &current);
    if (current.right != client.right || current.bottom != client.bottom)
        SetWindowPos(i.gameSubOverlay, HWND_TOP, 0, 0, client.right, client.bottom, SWP_NOACTIVATE);

    const auto& s = i.snapshot;
    const bool playing = gameSubPlaybackAllowed(s.running, s.image, s.failed, i.openingSource,
                                                s.transport == engine::TransportState::Playing);
    std::vector<SubtitleLine> lines;
    const auto appearance = i.gameSubAppearance();
    const auto mode = static_cast<GameSubDisplayMode>(gameSubDisplayMode());
    const double fontSize = appearance.size == 0 ? 24.0 : appearance.size == 1 ? 27.0 : 32.0;
    const int alignment = appearance.position == GameSubPosition::Top ? 8 : 2;
    const auto textFor = [mode](const QString& original, const QString& translated) {
        if (mode == GameSubDisplayMode::OriginalOnly) return original;
        if (mode == GameSubDisplayMode::Bilingual) {
            if (original.isEmpty()) return translated;
            if (translated.isEmpty() || translated == original) return original;
            return original + QLatin1Char('\n') + translated;
        }
        return translated.isEmpty() ? original : translated;
    };
    const auto source = gameSub_->captionSource();
    const bool sourceVisible = source == GameSubSource::Npc ? impl_->prefBool("gameSubNpcEnabled", true)
        : source == GameSubSource::Police ? impl_->prefBool("gameSubPoliceEnabled", true)
        : impl_->prefBool("gameSubRadioEnabled", true);
    if (playing && sourceVisible) {
        const auto channels = gameSub_->channelCaptions();
        const auto sourceLabel = gameSubSourceLabel(source);
        const auto label = sourceLabel.empty()
            ? QString{} : QString::fromWCharArray(sourceLabel.data(), int(sourceLabel.size()));
        bool first = true;
        if (!channels.isEmpty()) {
            for (const auto& value : channels) {
                const auto channel = value.toMap();
                if (!channel.value("visible", true).toBool()) continue;
                auto text = textFor(channel.value("original").toString(),
                                    channel.value("translation").toString());
                if (text.isEmpty()) continue;
                if (first && !label.isEmpty()) text.prepend(label);
                SubtitleLine line;
                line.text = text.toStdWString();
                line.style.size = fontSize;
                line.style.alignment = alignment;
                line.style.primary = 0xFFFFFFFFu;
                line.style.outline = 0xD0000000u;
                line.style.outlineWidth = 2.4;
                line.style.shadow = 1.8;
                lines.push_back(std::move(line));
                first = false;
            }
        } else {
            auto text = textFor(gameSub_->sourceText(), gameSub_->translatedText());
            if (!text.isEmpty()) {
                if (!label.isEmpty()) text.prepend(label);
                SubtitleLine line;
                line.text = text.toStdWString();
                line.style.size = fontSize;
                line.style.alignment = alignment;
                line.style.primary = 0xFFFFFFFFu;
                line.style.outline = 0xD0000000u;
                line.style.outlineWidth = 2.4;
                line.style.shadow = 1.8;
                lines.push_back(std::move(line));
            }
        }
    }

    SubtitleView view;
    view.scale = 1.0;
    view.outline = true;
    view.bottomMargin = i.subBottomInset;
    if (appearance.position == GameSubPosition::AboveOfficial && client.bottom > 0) {
        // Keep the band above the native 76-86% subtitle reserve; the value is
        // logical because the overlay renderer applies the window DPI itself.
        const float dpiScale = float(GetDpiForWindow(i.gameSubOverlay)) / 96.0f;
        view.bottomMargin += int(float(client.bottom) * 0.14f / std::max(1.0f, dpiScale));
    }
    view.preview = i.engine.previewView();
    view.videoWidth = s.metrics.resolution.output.width;
    view.videoHeight = s.metrics.resolution.output.height;
    if (lines.empty()) {
        if (i.gameSubOverlaySignature != QLatin1String("hidden")) {
            i.gameSubOverlaySignature = QStringLiteral("hidden");
            updateSubtitleOverlay(i.gameSubOverlay, lines, view);
        }
        return;
    }
    // Skip the shared renderer while the caption, geometry and style are
    // unchanged. Without this the two layered windows would invalidate each
    // other's one-window signature cache on every 60 Hz tick.
    QString signature = QStringLiteral("%1x%2/%3|%4|%5|%6/%7/%8/%9")
        .arg(client.right).arg(client.bottom).arg(GetDpiForWindow(i.gameSubOverlay))
        .arg(view.bottomMargin).arg(double(view.preview.zoom)).arg(double(view.preview.centerX))
        .arg(double(view.preview.centerY)).arg(view.videoWidth).arg(view.videoHeight);
    for (const auto& line : lines)
        signature += QStringLiteral("/%1@%2:%3").arg(QString::fromStdWString(line.text))
            .arg(line.style.size).arg(line.style.alignment);
    if (signature == i.gameSubOverlaySignature) return;
    i.gameSubOverlaySignature = signature;
    updateSubtitleOverlay(i.gameSubOverlay, lines, view);
}

} // namespace veyra::ui
