#pragma once
#include <windows.h>

// Which eye the desktop window shows: the game's own (left) or the right.
enum DesktopEyeMode { DESKTOP_EYE_LEFT = 0, DESKTOP_EYE_RIGHT = 1 };

// Finds the LibOVR mirror functions and attaches the ovr_CommitTextureSwapChain hook (which gives us
// the session). Call inside a Detours transaction; safe inside the loader lock.
void DesktopEye_AttachOvr(HMODULE libOVR);
// Finds IDXGISwapChain::Present with a throwaway device. Never call inside the loader lock.
bool DesktopEye_FindPresent();
// Attaches the Present hook. Call inside a Detours transaction.
void DesktopEye_AttachPresent();

void DesktopEye_SetMode(int mode);
// Per-eye FOV tangents the game renders with (Up, Down, Left, Right), from ovr_GetHmdDesc.
void DesktopEye_SetEyeFov(const float upDownLeftRight[2][4]);
