// ez_presets.h - EzEQ :: named preset library on disk
#pragma once
#include "ez_pfc.h"
#include "ez_state.h"
#include <string>
#include <vector>

namespace ezeq {

//! pfc's size type under its bare name. The real pfc declared t_size in the global
//! namespace, which is why every signature below (and the callers of them) reads a
//! plain `t_size`; the shim keeps it inside pfc, so it is brought back into scope
//! here instead of respelling every declaration.
using pfc::t_size;

//! A named preset. Slots are always MAX_BANDS wide so the on-disk format is a
//! single fixed record; that keeps loading trivial and lets hand-editing work.
struct Preset {
	State state;
};

//! Flat-file preset store beside the executable:
//!   <directory containing EzEQ.exe>\presets\*.fzeq
//! One file per preset. Loading lists the directory; there is no index file to
//! get out of sync, and because the library sits in the program's own folder the
//! whole thing - program and presets together - can be copied to another machine
//! and run there.
class PresetStore {
public:
	//! Construction deliberately does nothing at all.
	//!
	//! It used to call refresh(), which creates a directory and enumerates it, i.e.
	//! real file I/O. App is a file-scope object, so that ran before main(), where a
	//! failure has nowhere to be reported: the library just comes up empty and
	//! nothing says why. (In the foobar2000 component this was forked from, that
	//! same failure happened inside DllMain and made the host refuse to load the
	//! component at all.) Scanning the directory now happens in refresh(), called
	//! when the window is populated, where a failure is at least observable.
	PresetStore() = default;

	//! Re-reads the directory, creating it if it does not exist yet. Safe to call
	//! repeatedly; only ever from the UI thread, so that the I/O it does cannot
	//! happen during static initialisation.
	void refresh();

	//! Only saved files have indices here. Index zero is the first saved file.
	const std::vector<pfc::string8> & names() const { return m_names; }
	t_size count() const { return m_names.size(); }

	//! New names are normalised once. Existing stems are always used verbatim.
	static std::string fileStem(const char * name);
	static void label(State & s, const std::string & stem);
	static bool isFactory(const std::string & stem);
	//! Search the last directory snapshot. count() indicates no matching file.
	t_size find(const std::string & stem) const;

	bool load(t_size index, State & out) const;

	//! Saves under `name`; overwrites an existing preset of the same name.
	bool save(const char * name, const State & s, bool replaceExisting = true);
	//! Preserve the exact filename, including externally renamed long names.
	bool overwrite(t_size index, const State & s);

	//! True when a preset of this name exists.
	bool exists(const char * name) const;

	bool erase(t_size index);

	//! Absolute path of a preset file, in UTF-8, for display in the window.
	pfc::string8 pathOf(t_size index) const;

private:
	//! The preset directory as UTF-16: <exe dir>\presets. Empty when the module
	//! path cannot be read. Every file operation goes through this, because an
	//! install path can contain characters the ANSI file APIs cannot represent.
	static std::wstring directoryW();
	//! UTF-16 path of the preset at `index`; empty when there is no such preset.
	std::wstring pathOfW(t_size index) const;
	static bool readFile(const std::wstring & path, State & out);
	bool writeFile(const std::wstring & path, const std::string & stem, const State & s, bool replace);

	std::vector<std::wstring> m_files; // complete names from FindFirstFileW
	std::vector<pfc::string8> m_names;
};

//! Factory presets, compiled in so the plugin is useful before the user has
//! saved anything. These are starting points, not opinions.
struct FactoryPreset {
	const char * name;
	//! band index -> {type, freq, gainDb, q, slopeStep}; terminated by freq < 0
	struct Set { int band; int type; float freq; float gainDb; float q; int slope; };
};
t_size factoryPresetCount();
const char * factoryPresetName(t_size idx);
void factoryPresetLoad(t_size idx, State & out);

} // namespace ezeq
