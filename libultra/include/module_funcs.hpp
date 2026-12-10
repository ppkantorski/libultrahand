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

namespace ult::module {

    // On the Switch 2 a system module is a kaiHEN plugin, /kaihen/plugins/<name>.nso, named
    // by that file name ("sys-tune"). Every call works through HEN's homebrew session (opened
    // for the call and closed after it), never through pm or sm:
    //   - every plugin shares HEN's program ID, so ending a program by ID could end HEN;
    //   - HEN forwards every program's sm lookups on one session, and a lookup sm holds (a
    //     service not registered, or one with no session free) stops HEN for everyone. So no
    //     name a package gives is ever looked up in sm.
    // A name that is not a valid plugin name (empty, too long, or with / \ :) is refused.

    // The plugin's file is on the SD card (whether it runs or not)
    bool exists(const std::string& name);

    // HEN runs it (Running, or started at boot and not yet identified). Closing is not active.
    bool isActive(const std::string& name);

    // Starts it from its file (HEN writes its package afresh). Fails when it already runs.
    bool start(const std::string& name);

    // Asks it to close (HEN waits up to 5 seconds), then ends it if it still runs; force: ends
    // it at once. Fails when it does not run. Refused for "ovll" (Ultrahand's own process).
    bool stop(const std::string& name, bool force = false);

    // Stops it if it runs (as stop), then starts it from its current file. Refused for "ovll".
    bool restart(const std::string& name, bool force = false);

    // A running plugin that publishes an IPC service under this name (HEN's list: no lookup)
    bool serviceExists(const std::string& name);

    // Sends a command with no input or output to that plugin's service, on a fresh session
    // closed after it. The dispatch's result; a failure when no such service is published.
    Result serviceExec(const std::string& name, u32 command);
}

#endif
