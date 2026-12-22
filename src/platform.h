#pragma once
// ZSN_WIN = building the Windows code paths. Normally just _WIN32; the dev
// syntax-check script sets ZSN_FAKE_WIN32 on a Mac (defining _WIN32 there
// breaks the system C++ library).
#if defined(_WIN32) || defined(ZSN_FAKE_WIN32)
#define ZSN_WIN 1
#endif
