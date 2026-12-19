// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_button: holding the button for 10 seconds clears the admin password
// and nothing else.

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// `cleared` runs after the password is gone, so open sessions can end.
void lsb_button_start(void (*cleared)(void));

#ifdef __cplusplus
}
#endif
