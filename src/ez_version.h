// ez_version.h - the version, in one place.
//
// Read twice: by ez_ui.cpp for the subtitle under the window title, and by
// ez_app.rc for the executable's VERSIONINFO - which is what Explorer's Details
// tab shows and what any "did the overwrite actually take?" check reads.
//
// The reason it lives here rather than in either file: the upgrade for this
// program is "unzip over the old folder", so the two answers have to agree. Two
// copies of a version string drift apart at the first release where someone
// updates one of them, and the failure is silent - the window says 0.2.4 while
// the file the user just copied says 0.2.2.
//
// ASCII only, no BOM: rc.exe reads a BOM-less file as the system ANSI codepage,
// and every file it touches has to survive that.

#define EZEQ_VERSION_MAJOR 0
#define EZEQ_VERSION_MINOR 2
#define EZEQ_VERSION_PATCH 9
#define EZEQ_VERSION_BUILD 0

//! Keep in step with the four numbers above - rc's preprocessor cannot build a
//! string out of them, so this is the one line that has to be edited by hand.
#define EZEQ_VERSION_STR "0.2.9"
