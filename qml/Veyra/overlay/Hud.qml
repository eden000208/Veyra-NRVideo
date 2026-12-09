// SPDX-License-Identifier: GPL-3.0-only
// Installed as GameSub/ui/Hud.qml. No Veyra objects, Theme or private imports.
// 2.2.0 renders this through the layered HWND HUD host; the C++ side supplies
// layout/pixelRatio, so this file stays independent of the D3D12 swapchain.
import QtQuick

Item {
    id: root
    readonly property int hudApiVersion: 1
    property var hudState: ({})
    readonly property bool hasContent: layer.hasContent
    readonly property var state: hudState || ({})
    enabled: false
    focus: false
    activeFocusOnTab: false

    VideoOverlayLayer {
        id: layer
        anchors.fill: parent
        videoRect: root.state.layout ? root.state.layout.videoRect : Qt.rect(0,0,width,height)
        layoutData: root.state.layout || null
        pixelRatio: root.state.pixelRatio || root.Screen.devicePixelRatio
        currentTimeSec: Number(root.state.timeSeconds || 0)
        gameSubCaption: root.state.active === false ? null : root.state.caption || null
        gameSubMusic: root.state.active === false ? null : root.state.music || null
        radioEnabled: root.state.radioEnabled !== false
        npcEnabled: root.state.npcEnabled !== false
        musicEnabled: root.state.musicEnabled !== false
        policeEnabled: root.state.policeEnabled !== false
        musicPosition: root.state.musicPosition || "right"
        musicSize: Number(root.state.musicSize === undefined ? 1 : root.state.musicSize)
        gameSubDisplayMode: Number(root.state.displayMode || 0)
        gameSubSize: Number(root.state.size === undefined ? 1 : root.state.size)
        gameSubPosition: root.state.position || "belowOfficial"
        bottomInset: Number(root.state.bottomInset || 0)
        reducedMotion: root.state.reducedMotion === true
        policeStatus: root.state.active === false ? null : root.state.policeStatus || null
        showPoliceStatus: Number(root.state.policeDisplayMode ?? 1) !== 0
        policePosition: root.state.policePosition || "topLeft"
    }
}
