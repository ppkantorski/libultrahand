/********************************************************************************
 * File: module_funcs.hpp
 * Author: ppkantorski
 * Description:
 *   System modules and their IPC services on the Switch 2 (kaiHEN), for the package
 *   commands `module`, `module_exists`, `module_is_active`, `ipc_exists` and `ipc-exec`.
 *   (On the Switch 1 those commands use Atmosphere's contents folders, pm and sm
 *   directly, in Ultrahand's utils.hpp; nothing here is built there.)
 *
 *   For the latest updates and contributions, visit the project's GitHub repository.
 *   (GitHub Repository: https://github.com/ppkantorski/Ultrahand-Overlay)
 *
 *   Note: Please be aware that this notice cannot be altered or removed. It is a part
 *   of the project's documentation and must remain intact.
 *
 *  Licensed under both GPLv2 and CC-BY-4.0
 *  Copyright (c) 2024-2026 ppkantorski
 ********************************************************************************/

#pragma once

#if defined(__SWITCH2__)

#include <switch.h>
#include <string>
#include <vector>

namespace ult::module {

    // On the Switch 2 a system module is a kaiHEN plugin in its own folder,
    // /kaihen/plugins/<name>/<name>.nso, named by that folder ("sys-tune"). Every call works
    // through HEN's homebrew session (opened for the call and closed after it), never through
    // pm or sm:
    //   - every plugin shares HEN's program ID, so ending a program by ID could end HEN;
    //   - HEN forwards every program's sm lookups on one session, and a lookup sm holds (a
    //     service not registered, or one with no session free) stops HEN for everyone. So no
    //     name a package gives is ever looked up in sm.
    // A name that is not a valid plugin name (empty, too long, hidden, or with / \ :) is
    // refused.
    //
    // Settings: the plugin's optional /kaihen/plugins/<name>/toolbox.json, read as kaiHEN reads
    // it. "requires_reboot" (default false): a static module, not started or stopped while the
    // console runs. "load_priority" (default 50): lower starts first. Missing keys and keys of
    // another type keep their defaults; a file that is not one JSON object, or is over 1 KiB,
    // gives every default. Whether kaiHEN starts it at boot and on a HEN reload is
    // flags/manual.flag in the plugin's folder (there: not started), so a plugin update that
    // replaces toolbox.json keeps the user's choice; toolbox.json's old "auto_start" is ignored.
    //
    // Older layouts are still found: a loose /kaihen/plugins/<name>.nso (kaiHEN moves it into
    // its folder at boot) and /kaihen/plugins/.offload/<name>.nso (auto start off). Anything
    // that changes a plugin moves its file into the folder first (moveIntoFolder).

    // The plugin's file is on the SD card (its folder, or an older layout), running or not
    bool exists(const std::string& name);

    // kaiHEN starts it at boot: its folder has no flags/manual.flag (false for a plugin that
    // does not exist)
    bool autoStarts(const std::string& name);

    // A static module: its toolbox.json has "requires_reboot": true
    bool requiresReboot(const std::string& name);

    // Its toolbox.json, read once (the keys kaiHEN reads, with kaiHEN's defaults), and
    // autoStart: no flags/manual.flag
    struct Settings {
        bool autoStart      = true;
        bool requiresReboot = false;
        s32  loadPriority   = 50;   // lower starts first; ties in name order, case ignored
    };
    Settings settings(const std::string& name);

    // The order kaiHEN starts plugins in: load priority, then name (case ignored)
    bool startsBefore(const std::string& a, const Settings& as, const std::string& b, const Settings& bs);

    // Starts it at boot or not: off makes flags/manual.flag, on removes it; toolbox.json is
    // never written. Nothing runs or stops. True when the setting is as asked. Refused for
    // the loader, "nx-ovlloader" or "ovll" (without the loader, no overlay would start after a reboot).
    bool setAutoStart(const std::string& name, bool autoStart);

    // Moves a loose /kaihen/plugins/<name>.nso into its folder (replacing the one there, as
    // kaiHEN does), or an old /kaihen/plugins/.offload/<name>.nso (then with auto start off).
    // True when the plugin's file is in its folder afterwards.
    bool moveIntoFolder(const std::string& name);

    // HEN runs it (Running, or started at boot and not yet identified). Closing is not active.
    bool isActive(const std::string& name);

    // isActive for each name, in order, on one HEN session (a list's states: opening a session
    // through RO for each one is most of the time a check takes). All false when HEN can't be
    // reached.
    std::vector<bool> activeStates(const std::vector<std::string>& names);

    // Starts it from its file (HEN writes its package afresh), also when auto start is off.
    // Fails when it already runs, and for a static module.
    bool start(const std::string& name);

    // Asks it to close (HEN waits up to 5 seconds), then ends it if it still runs; force: ends
    // it at once. Fails when it does not run. Refused for the loader (Ultrahand's own process) and
    // for a static module.
    bool stop(const std::string& name, bool force = false);

    // Stops it if it runs (as stop), then starts it from its current file. Refused for the loader
    // and for a static module.
    bool restart(const std::string& name, bool force = false);

    // A running plugin that publishes an IPC service under this name (HEN's list: no lookup)
    bool serviceExists(const std::string& name);

    // Sends a command with no input or output to that plugin's service, on a fresh session
    // closed after it. The dispatch's result; a failure when no such service is published.
    Result serviceExec(const std::string& name, u32 command);

    // The plugin's version, read from its file (no IPC): the version field of its header, the
    // module name block at the start of its read-only data ({0, length, name}), which a
    // plugin can follow, 4-aligned, with {"NXVR", u32 length, version text}; else a
    // "<lineName> v<version>" line in that data (lineName: the plugin's name when empty;
    // nx-ovlloader's is "nx-ovlloader"). As written ("v2.0.4" stays so); "" when there is none.
    std::string version(const std::string& name, const std::string& lineName = "");

    // The title ID of the game a homebrew loader (nx2-flow, N Launcher) runs inside application, as
    // Lite Salt knows it; 0 when there is none, or Lite Salt doesn't run: application is the game.
    u64 loadedGame(u64 application);

    // The same game's build ID (all zero while Lite Salt doesn't know it). False: no such game.
    bool loadedBuildId(u64 application, u8 (&id)[32]);
}

#endif
