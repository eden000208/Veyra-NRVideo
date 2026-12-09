// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Radio-only HUD host for the 2.2.0 layered-window display path.
//
// The GameSub QML package (GameSub/ui/Hud.qml, or the copy shipped in
// qml/Veyra/overlay) is rendered offscreen through QQuickRenderControl into a
// QImage, then handed to a layered child HWND with UpdateLayeredWindow. This
// keeps the 2.2.0 video swapchain untouched: there is no D3D12 overlay pass,
// no RecordingHud and no second composed window.
#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QUrl>
#include <QVariantMap>

#include <windows.h>

#include <memory>

namespace veyra::ui {

class GameSubOverlayHost final : public QObject {
    Q_OBJECT
public:
    explicit GameSubOverlayHost(QObject* parent = nullptr);
    ~GameSubOverlayHost() override;

    // Creates the layered child window under `parent`. Safe to call once.
    bool attach(HWND parent);
    void detach();

    // Loads (or reloads) the HUD entry QML. The root object must expose
    // hudApiVersion == 1, hudState and hasContent.
    bool setSource(const QUrl& source);

    // `state` is the 2.2.5 Main.qml hudState snapshot (PORT_UI.md 4.2).
    void setState(const QVariantMap& state);
    void setActive(bool active);

    bool loaded() const;
    bool failed() const;
    HWND window() const;

signals:
    void loadFailed(const QString& message);
    // Exposed for a possible recording phase; the layered path uses it directly.
    void frameReady(const QImage& image);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace veyra::ui
