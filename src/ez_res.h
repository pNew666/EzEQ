// ez_res.h - resource ids shared by the .rc file and the code that loads them.
//
// Included by BOTH the C++ translation units and src\ez_app.rc. rc.exe runs its
// own preprocessor, so this header must stay free of anything it cannot parse -
// no #pragma once (rc tolerates it, but an include guard is unambiguous), no
// C++ constructs, no includes.
//
// The ids live here rather than being repeated as a literal in two files because
// a resource that is compiled under one number and loaded under another fails
// silently: LoadImageW returns NULL, the window simply has no icon, and nothing
// anywhere reports an error.

#ifndef EZEQ_RES_H
#define EZEQ_RES_H

//! The application icon. Six images (16/32/48/64/128/256), all 32 bpp, so Windows
//! can pick the right one for the title bar, the taskbar, Alt-Tab and Explorer's
//! large-icon view without scaling a small bitmap up.
#define IDI_EZEQ_APP 101

#endif // EZEQ_RES_H
