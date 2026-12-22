import QtQuick
import QtQuick.Layouts
import io.github.hythamjurdi.mural as Mural

// Plasma binds every cfg_<Key> property to the matching entry in contents/config/main.xml.
ColumnLayout {
    id: root
    property string cfg_WallpaperPath
    property bool cfg_PlaylistEnabled
    property var cfg_Playlist
    property int cfg_PlaylistMode
    property int cfg_PlaylistIntervalMin
    property bool cfg_PlaylistShuffle
    property string cfg_PlaylistSchedule
    property bool cfg_PlaylistPauseWhenHidden
    property int cfg_Fps
    property int cfg_Scaling
    property int cfg_ScalingAnchor
    property real cfg_Speed
    property bool cfg_AudioEnabled
    property int cfg_Volume
    property bool cfg_AutoMuteOtherAudio
    property int cfg_ActionFullscreenThis
    property int cfg_ActionFullscreenOther
    property bool cfg_BorderlessCountsAsFullscreen
    property bool cfg_OnlyActiveFullscreen
    property int cfg_ActionMaximizedThis
    property int cfg_ActionMaximizedOther
    property int cfg_ActionGameRunning
    property var cfg_GameAppIds
    property int cfg_ActionLocked
    property int cfg_ActionBattery
    property string cfg_AudioDevice
    property bool cfg_SpanScreens
    property int cfg_ActionIdle
    property int cfg_IdleMinutes
    property var cfg_IgnoredApps
    property string cfg_AppRules
    property int cfg_ResumeDelayMs
    property int cfg_StopDelayMs
    property int cfg_StoppedDisplay
    property string cfg_BackgroundColor
    property int cfg_RenderMode
    property string cfg_Hwdec
    property int cfg_VideoOutput
    property int cfg_WebMemoryMode
    property int cfg_SceneEngine
    property real cfg_SceneRenderScale
    property int cfg_SceneTextureLimit
    property bool cfg_SceneShadows
    property int cfg_VramMode
    property int cfg_VideoEngine
    property bool cfg_SceneMouse
    property bool cfg_SceneDisableParticles
    property bool cfg_SceneDisableParallax
    property bool cfg_AudioReactive
    property int cfg_MemoryLimitMb
    property int cfg_CpuLimitPercent
    property bool cfg_PixelShift
    property int cfg_PixelShiftMinutes
    property int cfg_IdleDimPercent
    property bool cfg_AccentFromWallpaper
    property bool cfg_LockScreenSync
    property bool cfg_DebugOverlay
    property bool cfg_Crossfade
    property var cfg_MenuItems
    implicitWidth: 900
    implicitHeight: 720

    Mural.SettingsView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        cfgRoot: root
    }
}
