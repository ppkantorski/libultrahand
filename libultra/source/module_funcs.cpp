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
#include <cstdio>
#include <vector>
#include <algorithm>
#include <memory>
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

        std::string pluginPath(const std::string& name)  { return "sdmc:/kaihen/plugins/" + name + ".nso"; }
        std::string offloadPath(const std::string& name) { return "sdmc:/kaihen/plugins/.offload/" + name + ".nso"; }
        const std::string kOffloadDir = "sdmc:/kaihen/plugins/.offload/";

        // An offloaded plugin's file in /kaihen/plugins for as long as this lives (HEN reads it
        // only from there), then back in .offload. Nothing for a plugin that is not offloaded.
        class FileOnLoan {
        public:
            explicit FileOnLoan(const std::string& name) : m_name(name) {
                if (!isFile(pluginPath(name)) && isFile(offloadPath(name)))
                    m_moved = std::rename(offloadPath(name).c_str(), pluginPath(name).c_str()) == 0;
            }
            ~FileOnLoan() {
                if (m_moved && std::rename(pluginPath(m_name).c_str(), offloadPath(m_name).c_str()) != 0)
                    log("module: " + m_name + " could not go back to .offload (it now starts at boot)");
            }
            FileOnLoan(const FileOnLoan&) = delete;
            FileOnLoan& operator=(const FileOnLoan&) = delete;
        private:
            std::string m_name;
            bool m_moved = false;
        };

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
            std::unique_ptr<FileOnLoan> loan;   // (a restart starts it from its file)
            if (restart) loan = std::make_unique<FileOnLoan>(text);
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
        return makeName(text, name) && (isFile(pluginPath(text)) || isFile(offloadPath(text)));
    }

    bool isOffloaded(const std::string& text) {
        HenPluginName name;
        return makeName(text, name) && !isFile(pluginPath(text)) && isFile(offloadPath(text));
    }

    bool setAutoStart(const std::string& text, bool autoStart) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        if (!autoStart && isSelf(text)) {
            log("module: " + text + " is the overlay loader, kept in /kaihen/plugins");
            return false;
        }
        const std::string from = autoStart ? offloadPath(text) : pluginPath(text);
        const std::string to   = autoStart ? pluginPath(text) : offloadPath(text);
        if (isFile(to) && !isFile(from)) return true;   // already there
        if (!isFile(from) || isFile(to)) return false;  // (none, or one in each: left as they are)
        if (!autoStart) createDirectory(kOffloadDir);
        if (std::rename(from.c_str(), to.c_str()) != 0) {
            log("module: " + text + " could not be moved to " + to);
            return false;
        }
        return true;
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
        FileOnLoan loan(text);   // (an offloaded plugin: HEN reads its file from /kaihen/plugins)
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

    namespace {
        // LZ4 block format (how elf2nso packs a segment). False on anything malformed.
        bool lz4Decompress(const u8* src, size_t srcSize, u8* dst, size_t dstSize) {
            size_t ip = 0, op = 0;
            const auto length = [&](size_t& n) {
                u8 b;
                do {
                    if (ip >= srcSize) return false;
                    b = src[ip++];
                    n += b;
                } while (b == 255);
                return true;
            };
            while (ip < srcSize) {
                const u8 token = src[ip++];
                size_t lit = token >> 4;
                if (lit == 15 && !length(lit)) return false;
                if (lit > srcSize - ip || lit > dstSize - op) return false;
                std::memcpy(dst + op, src + ip, lit);
                ip += lit;
                op += lit;
                if (ip >= srcSize) break;   // the last sequence has literals only
                if (srcSize - ip < 2) return false;
                const size_t offset = src[ip] | (static_cast<size_t>(src[ip + 1]) << 8);
                ip += 2;
                if (offset == 0 || offset > op) return false;
                size_t len = token & 15;
                if (len == 15 && !length(len)) return false;
                len += 4;
                if (len > dstSize - op) return false;
                for (size_t i = 0; i < len; ++i, ++op)   // (may overlap: byte by byte)
                    dst[op] = dst[op - offset];
            }
            return op == dstSize;
        }

        bool isVersionChar(u8 c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   c == '.' || c == '+' || c == '-' || c == '_';
        }

        // The NSO's read-only segment, unpacked (empty on any failure)
        std::vector<u8> readOnlySegment(const std::string& path) {
            std::vector<u8> ro;
            FILE* fp = std::fopen(path.c_str(), "rb");
            if (!fp) return ro;
            u8 header[0x100];
            do {
                if (std::fread(header, 1, sizeof(header), fp) != sizeof(header) ||
                    std::memcmp(header, "NSO0", 4) != 0)
                    break;
                const auto u32At = [&](size_t off) {
                    u32 v;
                    std::memcpy(&v, header + off, sizeof(v));
                    return v;
                };
                const u32 flags      = u32At(0x0C);
                const u32 roFileOff  = u32At(0x20);
                const u32 roSize     = u32At(0x28);   // unpacked
                const u32 roFileSize = u32At(0x64);   // as stored
                const bool packed    = (flags & 2) != 0;
                constexpr u32 kMaxSegment = 4u << 20;
                if (!roSize || roSize > kMaxSegment || !roFileSize || roFileSize > kMaxSegment) break;
                if (!packed && roFileSize != roSize) break;
                std::vector<u8> stored(roFileSize);
                if (std::fseek(fp, roFileOff, SEEK_SET) != 0 ||
                    std::fread(stored.data(), 1, roFileSize, fp) != roFileSize)
                    break;
                if (!packed) {
                    ro = std::move(stored);
                    break;
                }
                ro.resize(roSize);
                if (!lz4Decompress(stored.data(), stored.size(), ro.data(), ro.size()))
                    ro.clear();
            } while (false);
            std::fclose(fp);
            return ro;
        }
    }

    std::string version(const std::string& text, const std::string& lineName) {
        HenPluginName name;
        if (!makeName(text, name)) return {};
        const std::vector<u8> ro = readOnlySegment(isFile(pluginPath(text)) ? pluginPath(text) : offloadPath(text));
        if (ro.empty()) return {};

        // The header's version field: "NXVR", its length and text, 4-aligned in the first 512
        // bytes (after the name, which the linker may write ahead of the plugin's own)
        const size_t headEnd = std::min<size_t>(ro.size(), 512);
        for (size_t off = 0; off + 8 <= headEnd; off += 4) {
            if (std::memcmp(ro.data() + off, "NXVR", 4) != 0) continue;
            u32 length = 0;
            std::memcpy(&length, ro.data() + off + 4, 4);
            if (length == 0 || length > 32 || off + 8 + length > ro.size()) continue;
            const u8* v = ro.data() + off + 8;
            if (std::all_of(v, v + length, isVersionChar))
                return std::string(reinterpret_cast<const char*>(v), length);
        }

        // Else "<lineName> v<version>" (or "<lineName> <version>") anywhere in the segment
        const std::string needle = (lineName.empty() ? text : lineName) + " ";
        const u8* begin = ro.data();
        const u8* end   = begin + ro.size();
        for (const u8* at = begin; (at = std::search(at, end, needle.begin(), needle.end())) != end; ++at) {
            if (at != begin && isVersionChar(at[-1])) continue;   // (the tail of a longer name)
            const u8* v = at + needle.size();
            const u8* d = (v < end && (*v == 'v' || *v == 'V')) ? v + 1 : v;
            if (d >= end || *d < '0' || *d > '9') continue;
            const u8* e = d;
            while (e < end && isVersionChar(*e) && e - v < 32) ++e;
            return std::string(reinterpret_cast<const char*>(v), e - v);
        }
        return {};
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
