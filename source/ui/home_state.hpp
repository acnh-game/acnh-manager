#pragma once

/* Which of the eight home-screen states the app is in.

   Pure logic on purpose: this single decision drives the whole home screen (headline, colour,
   primary button), so it is testable without a console.  The app fills the inputs from the
   environment report, the gate verdict, the install plan and the update check. */

#include <vector>

#include "ui/action.hpp"

namespace acnh_manager::ui {

enum class HomeKind {
    GameMissing,     /* no Animal Crossing on this console, or its info is unreadable */
    Unsupported,     /* the game is here, but this build cannot be handled */
    Failed,          /* the last install / uninstall attempt failed */
    Incomplete,      /* the record says installed, but the files are not (all) on the card */
    Repair,          /* installed files are missing or no longer match */
    NeedsInstall,    /* ready to install: nothing is installed yet */
    UpdateAvailable, /* installed, and the update check found a newer agent */
    UpToDate,        /* installed and current */
};

struct HomeInputs {
    /* The console reports the game's Application content meta.  A bare 1.0.0 copy counts -- its
       title version is 0, which is a version, so presence must never be derived from it. */
    bool game_found{false};
    bool supported{false};     /* gate verdict is Supported (build matches the manifest) */
    bool last_failed{false};   /* the previous install/uninstall ended in an error */
    bool files_incomplete{false}; /* the card no longer matches the install record */
    bool repair_needed{false};    /* plan says Repair */
    bool fresh_install{false};    /* plan says Install (nothing recorded yet) */
    bool newer_agent{false};      /* update check found a newer agent version */
};

inline HomeKind Classify(const HomeInputs &in) {
    /* A missing game or an unsupported build outranks everything: with those, no amount of
       installing helps, and the user needs to know why before they press anything. */
    if (!in.game_found) {
        return HomeKind::GameMissing;
    }
    if (!in.supported) {
        return HomeKind::Unsupported;
    }
    /* A failure is shown until something succeeds, even if the plan now says "install". */
    if (in.last_failed) {
        return HomeKind::Failed;
    }
    /* The card disagreeing with the record outranks the record's own verdict: it is the one
       case where "installed" would be a lie (the player deleted or renamed the game directory
       behind the app's back). */
    if (in.files_incomplete) {
        return HomeKind::Incomplete;
    }
    if (in.repair_needed) {
        return HomeKind::Repair;
    }
    if (in.fresh_install) {
        return HomeKind::NeedsInstall;
    }
    return in.newer_agent ? HomeKind::UpdateAvailable : HomeKind::UpToDate;
}

/* Adding or removing the shortcut is possible only when neither this applet nor a suspended
   Application instance is running from the shortcut title.  NS rejects the operation while
   either process exists. */
inline bool ForwarderActionBlocked(bool application_mode, bool shortcut_process_running) {
    return application_mode || shortcut_process_running;
}

enum class HomeMoveDirection { None, Up, Down, Left, Right };

/* Home is laid out as rows: primary / optional pair / shortcut.  Up and Down move only to the
   adjacent row; Left and Right move only within the current row.  The button rectangles are the
   single source of truth, and movement never wraps. */
inline int MoveHomeFocus(const std::vector<Action> &actions, int current,
                         HomeMoveDirection direction) {
    if (direction == HomeMoveDirection::None) {
        return current;
    }
    const Action *from = nullptr;
    for (const Action &action : actions) {
        if (action.id == current) {
            from = &action;
            break;
        }
    }
    if (from == nullptr) {
        return FirstEnabled(actions);
    }
    const int from_x = from->rect.x + from->rect.w / 2;

    if (direction == HomeMoveDirection::Up || direction == HomeMoveDirection::Down) {
        const int step = direction == HomeMoveDirection::Up ? -1 : +1;
        int target_y = 0;
        bool have_row = false;
        for (const Action &action : actions) {
            if (!action.enabled || !action.focusable || action.rect.y == from->rect.y) {
                continue;
            }
            const int delta = action.rect.y - from->rect.y;
            if (delta * step <= 0) {
                continue;
            }
            if (!have_row ||
                (step < 0 ? action.rect.y > target_y : action.rect.y < target_y)) {
                target_y = action.rect.y;
                have_row = true;
            }
        }
        if (!have_row) {
            return current;
        }
        int best = current;
        int best_distance = 0;
        for (const Action &action : actions) {
            if (!action.enabled || !action.focusable || action.rect.y != target_y) {
                continue;
            }
            const int center_x = action.rect.x + action.rect.w / 2;
            const int distance = AbsInt(center_x - from_x);
            if (best == current || distance < best_distance) {
                best = action.id;
                best_distance = distance;
            }
        }
        return best;
    }

    const int step = direction == HomeMoveDirection::Left ? -1 : +1;
    int best = current;
    int best_distance = 0;
    for (const Action &action : actions) {
        if (!action.enabled || !action.focusable || action.rect.y != from->rect.y) {
            continue;
        }
        const int center_x = action.rect.x + action.rect.w / 2;
        const int delta = center_x - from_x;
        if (delta * step <= 0) {
            continue;
        }
        const int distance = AbsInt(delta);
        if (best == current || distance < best_distance) {
            best = action.id;
            best_distance = distance;
        }
    }
    return best;
}

/* The primary action is Home's initial focus when it is enabled.  If it is disabled (for
   example, "already up to date"), start on the next enabled control instead. */
inline int DefaultHomeFocus(const std::vector<Action> &actions, int anchor_id) {
    for (const Action &action : actions) {
        if (action.id == anchor_id && action.enabled && action.focusable) {
            return action.id;
        }
    }
    return FirstEnabled(actions);
}

/* When the primary button was disabled, the fallback focus sits on the check button.  If a
   background update check makes the primary actionable, move the focus with it so the player can
   press A immediately.  Never steal focus from a control the player deliberately chose. */
inline int HomeFocusAfterPrimaryChange(int current, bool was_enabled, bool now_enabled,
                                       int primary_id, int check_id) {
    return !was_enabled && now_enabled && current == check_id ? primary_id : current;
}

/* D-pad and stick both produce cardinal directions.  Vertical keys win when the user presses two
   directions in one poll; a lone press is the normal path. */
inline HomeMoveDirection HomeDirectionFromButtons(bool up, bool right, bool down, bool left) {
    if (up) return HomeMoveDirection::Up;
    if (down) return HomeMoveDirection::Down;
    if (left) return HomeMoveDirection::Left;
    if (right) return HomeMoveDirection::Right;
    return HomeMoveDirection::None;
}

/* A pushed stick uses its dominant axis.  Ties keep the historical vertical behaviour. */
inline HomeMoveDirection HomeDirectionFromStick(int x, int y, int dead_zone) {
    const int abs_x = x < 0 ? -x : x;
    const int abs_y = y < 0 ? -y : y;
    if (abs_x > abs_y) {
        if (x > dead_zone) {
            return HomeMoveDirection::Right;
        }
        if (x < -dead_zone) {
            return HomeMoveDirection::Left;
        }
        return HomeMoveDirection::None;
    }
    if (y > dead_zone) {
        return HomeMoveDirection::Up;
    }
    if (y < -dead_zone) {
        return HomeMoveDirection::Down;
    }
    return HomeMoveDirection::None;
}

}  // namespace acnh_manager::ui
