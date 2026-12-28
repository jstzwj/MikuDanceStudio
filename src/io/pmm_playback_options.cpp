#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "pmm_playback_options.hpp"

#include <cstdio>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "pmm_io_common.hpp"

namespace mikudancestudio {

void RestorePmmPlaybackOptions(MMDApp* app, HWND main, int fd, char* text,
                               unsigned char& playbackByte) {
    // At EOF the camera mode and the scratch byte shared with media settings are independent.
    pmm_io::Rd(fd, &app->state.cameraReferenceMode, 1);
    const auto reference = app->CameraReferenceMode();
    SendMessageA(GetDlgItem(main, panel::kCameraRefModelCheckbox), BM_SETCHECK,
                 reference == CameraAttachmentReference::ModelRoot, 0);
    SendMessageA(GetDlgItem(main, panel::kCameraRefBoneCheckbox), BM_SETCHECK,
                 reference == CameraAttachmentReference::SelectedBone, 0);

    const auto readOption = [&](unsigned char& option, int control) {
        pmm_io::Rd(fd, &playbackByte, 1);
        option = playbackByte != 0;
        CheckDlgButton(main, control, option ? BST_CHECKED : BST_UNCHECKED);
    };
    readOption(app->PlaybackLoopEnabled(), panel::kPlaybackLoopCheckbox);
    readOption(app->state.moveToPlaybackCursorOnStop, panel::kPlaybackReturnCheckbox);
    readOption(app->PlaybackStartsAtCurrentFrame(), panel::kPlaybackFromCurrentCheckbox);

    for (int control : {panel::kPlayStartFrameEdit, panel::kPlayStopFrameEdit}) {
        std::int32_t frame = 0;
        pmm_io::Rd(fd, &frame, sizeof frame);
        HWND item = GetDlgItem(main, control);
        SendMessageA(item, EM_SETSEL, 0, GetWindowTextLengthA(item));
        sprintf_s(text, 0x100, "%d", frame);
        SendMessageA(item, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
    }
}

} // namespace mikudancestudio
