/********************************************************************************
 * File: module_funcs.cpp
 * Author: ppkantorski
 * Description:
 *   System modules and their IPC services on the Switch 2 (kaiHEN plugins): see
 *   module_funcs.hpp.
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

#include "module_funcs.hpp"

#if defined(__SWITCH2__)

#include <kaihen.h>
#include <cstring>
#include "path_funcs.hpp"
#include "debug_funcs.hpp"
#include "global_vars.hpp"

namespace ult::module {

    namespace {

        // HEN's homebrew session, through RO (the ldr:ro session nx-ovlloader gives the overlay)
        class Hen {
        public:
            Hen() {
                Service ro = {};
                m_rc = kaihenGetRoSession(&ro);
                if (R_SUCCEEDED(m_rc))
                    m_rc = kaihenOpenHomebrewSession(&ro, &m_s);
            }
            ~Hen() { if (R_SUCCEEDED(m_rc)) serviceClose(&m_s); }
            Hen(const Hen&) = delete;
            Hen& operator=(const Hen&) = delete;
            bool ok() const { return R_SUCCEEDED(m_rc); }
            Service* get() { return &m_s; }
        private:
            Service m_s = {};
            Result  m_rc = 0;
        };

        // HEN's rule (validPluginName), and room for the terminating NUL
        bool makeName(const std::string& text, HenPluginName& out) {
            std::memset(&out, 0, sizeof(out));
            if (text.empty() || text.size() >= sizeof(out.name) ||
                text.find_first_of("/\\:") != std::string::npos ||
                text.find('\0') != std::string::npos)
                return false;
            std::memcpy(out.name, text.data(), text.size());
            return true;
        }

        // Ultrahand runs in ovll's process: stopping it would end Ultrahand mid-command
        bool isSelf(const std::string& name) {
            return name.size() == 4 && (name[0] | 0x20) == 'o' && (name[1] | 0x20) == 'v' &&
                   (name[2] | 0x20) == 'l' && (name[3] | 0x20) == 'l';
        }

        void log([[maybe_unused]] const std::string& line) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging) logMessage(line);
            #endif
        }

        constexpr u64 kPollNs      = 50'000'000ULL;       // status polls
        constexpr u64 kBusyWaitNs  = 10'000'000'000ULL;   // another action, or a game launching
        constexpr u64 kActionMaxNs = 20'000'000'000ULL;   // HEN: 5 s to close, 5 s to be ready

        u64 elapsedNs(u64 startTick) { return armTicksToNs(armGetSystemTick() - startTick); }

        // Runs a plugin action and waits for its end: the action's result (its outcome in *out)
        Result runAction(Hen& hen, const HenPluginName& name, HenPluginAction action,
                         HenPluginActionStatus* out) {
            // Busy: another action runs, or HEN waits for a game launch to finish. Asked again.
            const u64 t0 = armGetSystemTick();
            Result rc;
            while ((rc = henRunPluginAction(hen.get(), &name, action)) == KAIHEN_RESULT_PLUGIN_BUSY &&
                   elapsedNs(t0) < kBusyWaitNs)
                svcSleepThread(kPollNs);
            if (R_FAILED(rc)) return rc;

            const u64 t1 = armGetSystemTick();
            for (;;) {
                HenPluginActionStatus status = {};
                rc = henGetPluginActionStatus(hen.get(), &status);
                if (R_FAILED(rc)) return rc;
                if (status.phase == HenPluginActionPhase_Finished) {
                    if (out) *out = status;
                    return status.result;
                }
                if (elapsedNs(t1) >= kActionMaxNs)
                    return MAKERESULT(Module_Libnx, LibnxError_Timeout);
                svcSleepThread(kPollNs);
            }
        }

        // A start's outcome: running (with or without a service)
        bool started(const HenPluginActionStatus& s) {
            return s.outcome == HenPluginOutcome_Published || s.outcome == HenPluginOutcome_Running ||
                   s.outcome == HenPluginOutcome_TooManyServices;
        }

        // Stop / Restart, then the forced one if the plugin still ran after HEN's 5 seconds
        bool stopOrRestart(const std::string& text, bool force, bool restart) {
            HenPluginName name;
            if (!makeName(text, name)) return false;
            if (isSelf(text)) {
                log("module: " + text + " is Ultrahand's own process, not stopped");
                return false;
            }
            Hen hen;
            if (!hen.ok()) return false;
            const HenPluginAction gentle = restart ? HenPluginAction_Restart : HenPluginAction_Stop;
            const HenPluginAction forced = restart ? HenPluginAction_ForceRestart : HenPluginAction_ForceStop;
            HenPluginActionStatus status = {};
            Result rc = runAction(hen, name, force ? forced : gentle, &status);
            if (rc == KAIHEN_RESULT_PLUGIN_STILL_RUNNING && !force) {
                log("module: " + text + " still ran after 5 s, ended");
                status = {};
                rc = runAction(hen, name, forced, &status);
            }
            if (R_FAILED(rc)) {
                log("module: " + std::string(restart ? "restart " : "stop ") + text + " failed, " +
                    std::to_string(rc));
                return false;
            }
            return restart ? started(status) : true;
        }

        // A published service of that name (HEN's list)
        bool published(Hen& hen, const HenPluginName& name) {
            u32 count = 0;
            if (R_FAILED(henGetPluginCount(hen.get(), &count))) return false;
            for (u32 i = 0; i < count; ++i) {
                HenPluginName listed = {};
                if (R_FAILED(henGetPluginName(hen.get(), i, &listed))) continue;
                listed.name[sizeof(listed.name) - 1] = '\0';
                if (std::strcmp(listed.name, name.name) == 0) return true;
            }
            return false;
        }
    }

    bool exists(const std::string& text) {
        HenPluginName name;
        return makeName(text, name) && isFile("sdmc:/kaihen/plugins/" + text + ".nso");
    }

    bool isActive(const std::string& text) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        Hen hen;
        if (!hen.ok()) return false;
        HenPluginProcess process = {};
        if (R_FAILED(henGetPluginProcess(hen.get(), &name, &process))) return false;
        return process.state == HenPluginState_Running || process.state == HenPluginState_Unknown;
    }

    bool start(const std::string& text) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        Hen hen;
        if (!hen.ok()) return false;
        HenPluginActionStatus status = {};
        const Result rc = runAction(hen, name, HenPluginAction_Start, &status);
        if (R_FAILED(rc) || !started(status)) {
            log("module: start " + text + " failed, " + std::to_string(rc) + " (outcome " +
                std::to_string(status.outcome) + ")");
            return false;
        }
        return true;
    }

    bool stop(const std::string& name, bool force)    { return stopOrRestart(name, force, false); }
    bool restart(const std::string& name, bool force) { return stopOrRestart(name, force, true); }

    bool serviceExists(const std::string& text) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        Hen hen;
        return hen.ok() && published(hen, name);
    }

    Result serviceExec(const std::string& text, u32 command) {
        HenPluginName name;
        if (!makeName(text, name)) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        Hen hen;
        if (!hen.ok()) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        // Only a published plugin is opened (HEN would refuse any other name, but asking first
        // keeps a mistyped name from reaching anything)
        if (!published(hen, name)) return MAKERESULT(Module_Libnx, LibnxError_NotFound);
        Service plugin = {};
        Result rc = henOpenPlugin(hen.get(), &name, &plugin);
        if (R_FAILED(rc)) return rc;
        rc = serviceDispatch(&plugin, command);
        serviceClose(&plugin);
        return rc;
    }
}

#endif
