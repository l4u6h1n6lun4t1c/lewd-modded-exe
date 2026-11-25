#pragma once
// LEWD AUTOTEST: unattended smoke-test mode, switched on by the -lewd_autotest command line flag.
// Without the flag every check below is false and the engine behaves exactly as before.
// Header-only on purpose: each module gets its own cached copy, no export needed.
#include <windows.h>
#include <string.h>

inline bool lewd_autotest()
{
	static const bool on = strstr(GetCommandLineA(), "-lewd_autotest") != nullptr;
	return on;
}

// Off-screen spot for the game window: just right of every monitor, so it renders but is never seen.
inline void lewd_autotest_window_pos(int& x, int& y)
{
	x = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 64;
	y = GetSystemMetrics(SM_YVIRTUALSCREEN);
}
