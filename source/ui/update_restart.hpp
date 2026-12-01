#pragma once

/* Pure decisions for leaving or relaunching the Manager.

   Only a Manager launched from its HOME Menu shortcut is a real Application and can call
   appletRestartProgram safely.  An album/hbl applet cannot relaunch itself safely: chain-loading
   through the reused hbl process can exhaust its display layers and leave a black screen. */

namespace acnh_manager::ui {

enum class RestartRequest {
    None,
    ChainLoad,   /* startup repair only: return to hbl and load the standard NRO */
    Application, /* HOME Menu shortcut only: appletRestartProgram() after cleanup */
};

enum class UpdateCompletion {
    None,
    RestartApplication,
    ExitApp,
};

inline UpdateCompletion DecideUpdateCompletion(bool update_installed,
                                               bool shortcut_application) {
    if (!update_installed) {
        return UpdateCompletion::None;
    }
    if (shortcut_application) {
        return UpdateCompletion::RestartApplication;
    }
    return UpdateCompletion::ExitApp;
}

}  // namespace acnh_manager::ui
