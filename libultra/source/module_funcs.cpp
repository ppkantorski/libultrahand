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
#include <strings.h>   // strcasecmp
#include <cstdio>
#include <vector>
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>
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

        // HEN's rule (validPluginName: no hidden names), and room for the terminating NUL
        bool makeName(const std::string& text, HenPluginName& out) {
            std::memset(&out, 0, sizeof(out));
            if (text.empty() || text.size() >= sizeof(out.name) || text[0] == '.' ||
                text.find_first_of("/\\:") != std::string::npos ||
                text.find('\0') != std::string::npos)
                return false;
            std::memcpy(out.name, text.data(), text.size());
            return true;
        }

        // Ultrahand runs in the loader's process: stopping it would end Ultrahand mid-command.
        // The loader's plugin is "nx-ovlloader" ("ovll" up to 2.0.4). (Case-insensitive, as
        // the SD card's file names.)
        bool isSelf(const std::string& name) {
            return strcasecmp(name.c_str(), "nx-ovlloader") == 0 || strcasecmp(name.c_str(), "ovll") == 0;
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

        const std::string kPluginsDir = "sdmc:/kaihen/plugins/";
        const std::string kOffloadDir = "sdmc:/kaihen/plugins/.offload/";   // (older layout)

        std::string folderPath(const std::string& name)  { return kPluginsDir + name; }
        std::string pluginPath(const std::string& name)  { return kPluginsDir + name + "/" + name + ".nso"; }
        std::string toolboxPath(const std::string& name) { return kPluginsDir + name + "/toolbox.json"; }
        std::string flagsPath(const std::string& name)   { return kPluginsDir + name + "/flags"; }
        std::string manualPath(const std::string& name)  { return kPluginsDir + name + "/flags/manual.flag"; }
        std::string loosePath(const std::string& name)   { return kPluginsDir + name + ".nso"; }
        std::string offloadPath(const std::string& name) { return kOffloadDir + name + ".nso"; }

        // kaiHEN's limit: a larger toolbox.json gives the defaults
        constexpr long kMaxToolboxSize = 1024;

        // The file the plugin starts from: a loose one first (kaiHEN moves it over the one in
        // the folder), then the folder's, then an old .offload one. "" when there is none.
        std::string executablePath(const std::string& name) {
            if (isFile(loosePath(name)))   return loosePath(name);
            if (isFile(pluginPath(name)))  return pluginPath(name);
            if (isFile(offloadPath(name))) return offloadPath(name);
            return {};
        }

        // toolbox.json as text ("" when it is missing or over kaiHEN's limit)
        std::string readToolboxText(const std::string& name) {
            std::string text;
            FILE* fp = std::fopen(toolboxPath(name).c_str(), "rb");
            if (!fp) return text;
            if (std::fseek(fp, 0, SEEK_END) == 0) {
                const long size = std::ftell(fp);
                if (size > 0 && size <= kMaxToolboxSize && std::fseek(fp, 0, SEEK_SET) == 0) {
                    text.resize(static_cast<size_t>(size));
                    if (std::fread(text.data(), 1, text.size(), fp) != text.size())
                        text.clear();
                }
            }
            std::fclose(fp);
            return text;
        }

        // toolbox.json read the way kaiHEN reads it (parsePluginToolbox in hen/plugin_image.hpp),
        // so the list shows what the next boot will do. Returns false for a file kaiHEN rejects,
        // which leaves every setting at its default.
        struct Cursor {
            const char* at;
            const char* end;
        };

        void skipSpace(Cursor& c) {
            while (c.at < c.end && (*c.at == ' ' || *c.at == '\t' || *c.at == '\n' || *c.at == '\r'))
                ++c.at;
        }

        bool take(Cursor& c, char ch) {
            skipSpace(c);
            if (c.at == c.end || *c.at != ch) return false;
            ++c.at;
            return true;
        }

        bool readString(Cursor& c, const char*& out, size_t& length) {
            if (!take(c, '"')) return false;
            const char* start = c.at;
            while (c.at < c.end) {
                const char ch = *c.at;
                if (ch == '"') {
                    out = start;
                    length = static_cast<size_t>(c.at - start);
                    ++c.at;
                    return true;
                }
                if (static_cast<unsigned char>(ch) < 0x20) return false;
                if (ch == '\\' && c.end - c.at < 2) return false;
                c.at += ch == '\\' ? 2 : 1;
            }
            return false;
        }

        bool isWordChar(char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                   ch == '+' || ch == '-' || ch == '.';
        }

        bool readWord(Cursor& c, const char*& out, size_t& length) {
            skipSpace(c);
            const char* start = c.at;
            while (c.at < c.end && isWordChar(*c.at)) ++c.at;
            out = start;
            length = static_cast<size_t>(c.at - start);
            return length != 0;
        }

        bool skipNested(Cursor& c) {
            u32 depth = 0;
            while (c.at < c.end) {
                const char ch = *c.at;
                if (ch == '"') {
                    const char* text;
                    size_t length;
                    if (!readString(c, text, length)) return false;
                    continue;
                }
                ++c.at;
                if (ch == '{' || ch == '[') {
                    ++depth;
                } else if (ch == '}' || ch == ']') {
                    if (--depth == 0) return true;
                }
            }
            return false;
        }

        bool sameText(const char* text, size_t length, const char* expected) {
            return std::strlen(expected) == length && std::memcmp(text, expected, length) == 0;
        }

        void readBool(const char* word, size_t length, bool& out) {
            if (sameText(word, length, "true"))       out = true;
            else if (sameText(word, length, "false")) out = false;
        }

        // A whole number, clamped to s32; anything else (1.5, 1e2) is ignored
        void readInteger(const char* word, size_t length, s32& out) {
            const bool negative = length && word[0] == '-';
            size_t i = negative ? 1 : 0;
            if (i == length) return;
            s64 value = 0;
            for (; i < length; ++i) {
                if (word[i] < '0' || word[i] > '9') return;
                if (value <= 0x7FFFFFFF) value = value * 10 + (word[i] - '0');
            }
            if (value > 0x7FFFFFFF) value = 0x7FFFFFFF;
            out = static_cast<s32>(negative ? -value : value);
        }

        bool parseToolbox(const std::string& text, Settings& out) {
            out = {};
            if (text.empty()) return false;
            Settings read;
            Cursor c = {text.data(), text.data() + text.size()};
            // A UTF-8 byte order mark, which kaiHEN skips as well
            if (text.size() >= 3 && std::memcmp(c.at, "\xEF\xBB\xBF", 3) == 0) c.at += 3;
            if (!take(c, '{')) return false;
            if (!take(c, '}')) {
                for (;;) {
                    const char* key;
                    size_t keyLength;
                    if (!readString(c, key, keyLength) || !take(c, ':')) return false;
                    skipSpace(c);
                    if (c.at == c.end) return false;
                    if (*c.at == '"') {
                        const char* value;
                        size_t length;
                        if (!readString(c, value, length)) return false;
                    } else if (*c.at == '{' || *c.at == '[') {
                        if (!skipNested(c)) return false;
                    } else {
                        const char* word;
                        size_t length;
                        if (!readWord(c, word, length)) return false;
                        if (sameText(key, keyLength, "requires_reboot"))
                            readBool(word, length, read.requiresReboot);
                        else if (sameText(key, keyLength, "load_priority"))
                            readInteger(word, length, read.loadPriority);
                    }
                    if (take(c, '}')) break;
                    if (!take(c, ',')) return false;
                }
            }
            skipSpace(c);
            if (c.at != c.end) return false;
            out = read;
            return true;
        }

        // The user's "don't start at boot": flags/manual.flag in the plugin's folder (kaiHEN
        // skips the plugin at boot and on a HEN reload while it exists). A file of its own, so a
        // plugin update that replaces toolbox.json keeps it. on: the flag is made; off: removed.
        bool writeManualFlag(const std::string& name, bool on) {
            const std::string flag = manualPath(name);
            if (!on) {
                if (isFile(flag) && std::remove(flag.c_str()) != 0) {
                    log("module: " + flag + " could not be removed");
                    return false;
                }
                rmdir(flagsPath(name).c_str());   // (only when it is empty now)
                return true;
            }
            if (isFile(flag)) return true;
            const std::string flags = flagsPath(name);
            if (!isDirectory(flags) && mkdir(flags.c_str(), 0777) != 0 && !isDirectory(flags)) {
                log("module: " + flags + " could not be made");
                return false;
            }
            FILE* fp = std::fopen(flag.c_str(), "wb");
            if (!fp || std::fclose(fp) != 0) {
                log("module: " + flag + " could not be written");
                return false;
            }
            return true;
        }

        // Moves from to the plugin's file, making its folder, over a file already there
        bool moveInto(const std::string& name, const std::string& from) {
            const std::string folder = folderPath(name);
            if (!isDirectory(folder)) {
                if (isFileOrDirectory(folder)) {
                    log("module: " + folder + " is a file, " + name + " not moved");
                    return false;
                }
                if (mkdir(folder.c_str(), 0777) != 0 && !isDirectory(folder))
                    return false;
            }
            const std::string to = pluginPath(name);
            if (isFile(to) && std::remove(to.c_str()) != 0)
                return false;
            if (std::rename(from.c_str(), to.c_str()) != 0) {
                log("module: " + from + " could not be moved to " + to);
                return false;
            }
            return true;
        }

        // A static module is never started or stopped while the console runs
        bool refusedAsStatic(const std::string& text) {
            if (!settings(text).requiresReboot) return false;
            log("module: " + text + " is a static module (requires_reboot), not started or stopped");
            return true;
        }

        // Stop / Restart, then the forced one if the plugin still ran after HEN's 5 seconds
        bool stopOrRestart(const std::string& text, bool force, bool restart) {
            HenPluginName name;
            if (!makeName(text, name)) return false;
            if (isSelf(text)) {
                log("module: " + text + " is Ultrahand's own process, not stopped");
                return false;
            }
            if (refusedAsStatic(text)) return false;
            Hen hen;
            if (!hen.ok()) return false;
            if (restart) moveIntoFolder(text);   // (a restart starts it from its folder)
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
        return makeName(text, name) && !executablePath(text).empty();
    }

    Settings settings(const std::string& text) {
        Settings out;
        HenPluginName name;
        if (!makeName(text, name)) return out;
        Settings read;
        if (parseToolbox(readToolboxText(text), read))
            out = read;
        // Only in an old .offload: auto start off, as that layout meant
        if (!isFile(loosePath(text)) && !isFile(pluginPath(text)) && isFile(offloadPath(text)))
            out.autoStart = false;
        // flags/manual.flag: not started at boot (kaiHEN ignores toolbox.json's old auto_start)
        if (isFile(manualPath(text)))
            out.autoStart = false;
        return out;
    }

    bool autoStarts(const std::string& text) {
        return exists(text) && settings(text).autoStart;
    }

    bool requiresReboot(const std::string& text) {
        return settings(text).requiresReboot;
    }

    bool startsBefore(const std::string& a, const Settings& as, const std::string& b, const Settings& bs) {
        if (as.loadPriority != bs.loadPriority) return as.loadPriority < bs.loadPriority;
        // kaiHEN's comparePluginNames: only A-Z fold to lower case
        const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i) {
            const int ca = lower(static_cast<unsigned char>(a[i]));
            const int cb = lower(static_cast<unsigned char>(b[i]));
            if (ca != cb) return ca < cb;
        }
        return a.size() < b.size();
    }

    bool moveIntoFolder(const std::string& text) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        if (isFile(loosePath(text)))
            return moveInto(text, loosePath(text));
        if (!isFile(pluginPath(text)) && isFile(offloadPath(text))) {
            if (!moveInto(text, offloadPath(text))) return false;
            // It was kept out of the boot: so it stays
            if (!isSelf(text)) writeManualFlag(text, true);
            rmdir(kOffloadDir.c_str());   // (only when it is empty now)
            return true;
        }
        return isFile(pluginPath(text));
    }

    bool setAutoStart(const std::string& text, bool autoStart) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        if (!autoStart && isSelf(text)) {
            log("module: " + text + " is the overlay loader, always started at boot");
            return false;
        }
        if (!moveIntoFolder(text)) return false;
        if (settings(text).autoStart == autoStart) return true;
        // flags/manual.flag made (off) or removed (on); toolbox.json is never written
        return writeManualFlag(text, !autoStart);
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

    std::vector<bool> activeStates(const std::vector<std::string>& texts) {
        std::vector<bool> out(texts.size(), false);
        Hen hen;
        for (size_t i = 0; i < texts.size(); ++i) {
            HenPluginName name;
            if (!makeName(texts[i], name)) continue;
            if (!hen.ok()) continue;
            HenPluginProcess process = {};
            if (R_FAILED(henGetPluginProcess(hen.get(), &name, &process))) continue;
            out[i] = process.state == HenPluginState_Running || process.state == HenPluginState_Unknown;
        }
        return out;
    }

    bool start(const std::string& text) {
        HenPluginName name;
        if (!makeName(text, name)) return false;
        if (refusedAsStatic(text)) return false;
        Hen hen;
        if (!hen.ok()) return false;
        moveIntoFolder(text);   // (an older layout: HEN starts it from its folder)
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
        // prefix: only the first dstSize bytes are wanted (src may be the start of the block)
        bool lz4Decompress(const u8* src, size_t srcSize, u8* dst, size_t dstSize, bool prefix = false) {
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
                if (prefix && lit > dstSize - op) lit = dstSize - op;   // (enough: the rest unread)
                if (lit > srcSize - ip || lit > dstSize - op) return false;
                std::memcpy(dst + op, src + ip, lit);
                ip += lit;
                op += lit;
                if (prefix && op == dstSize) return true;
                if (ip >= srcSize) break;   // the last sequence has literals only
                if (srcSize - ip < 2) return false;
                const size_t offset = src[ip] | (static_cast<size_t>(src[ip + 1]) << 8);
                ip += 2;
                if (offset == 0 || offset > op) return false;
                size_t len = token & 15;
                if (len == 15 && !length(len)) return false;
                len += 4;
                if (prefix && len > dstSize - op) len = dstSize - op;
                if (len > dstSize - op) return false;
                for (size_t i = 0; i < len; ++i, ++op)   // (may overlap: byte by byte)
                    dst[op] = dst[op - offset];
                if (prefix && op == dstSize) return true;
            }
            return op == dstSize;
        }

        bool isVersionChar(u8 c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   c == '.' || c == '+' || c == '-' || c == '_';
        }

        // The NSO's read-only segment, unpacked (empty on any failure). prefix: only its first
        // prefix bytes (fewer when it is shorter), reading only as much of the file as they need.
        std::vector<u8> readOnlySegment(const std::string& path, u32 prefix = 0) {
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
                // A prefix: at most LZ4's worst case for that many bytes (n + n/255 + 16)
                const bool part   = prefix != 0 && prefix < roSize;
                const u32  outLen = part ? prefix : roSize;
                const u32  inLen  = part ? std::min<u32>(roFileSize, packed ? prefix + prefix / 255 + 16 : prefix)
                                         : roFileSize;
                std::vector<u8> stored(inLen);
                if (std::fseek(fp, roFileOff, SEEK_SET) != 0 ||
                    std::fread(stored.data(), 1, inLen, fp) != inLen)
                    break;
                if (!packed) {
                    ro = std::move(stored);
                    break;
                }
                ro.resize(outLen);
                if (!lz4Decompress(stored.data(), stored.size(), ro.data(), ro.size(), part))
                    ro.clear();
            } while (false);
            std::fclose(fp);
            return ro;
        }
    }

    std::string version(const std::string& text, const std::string& lineName) {
        HenPluginName name;
        if (!makeName(text, name)) return {};
        const std::string path = executablePath(text);
        if (path.empty()) return {};

        // The header's version field: "NXVR", its length and text, 4-aligned in the first 512
        // bytes (after the name, which the linker may write ahead of the plugin's own). Only
        // those bytes are read (and the 40 a version there may run past them).
        {
            const std::vector<u8> head = readOnlySegment(path, 512 + 40);
            const size_t headEnd = std::min<size_t>(head.size(), 512);
            for (size_t off = 0; off + 8 <= headEnd; off += 4) {
                if (std::memcmp(head.data() + off, "NXVR", 4) != 0) continue;
                u32 length = 0;
                std::memcpy(&length, head.data() + off + 4, 4);
                if (length == 0 || length > 32 || off + 8 + length > head.size()) continue;
                const u8* v = head.data() + off + 8;
                if (std::all_of(v, v + length, isVersionChar))
                    return std::string(reinterpret_cast<const char*>(v), length);
            }
        }

        // No header field: the whole segment, for the line
        const std::vector<u8> ro = readOnlySegment(path);
        if (ro.empty()) return {};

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

    namespace {
        // Lite Salt's service (the caller closes it) and the game a loader runs in application; 0:
        // none, and nothing is open. (Its lite_salt_service.h; loadedGame since version 2.)
        u64 openLiteSalt(u64 application, Service& plugin) {
            HenPluginName name;
            if (!application || !makeName("lite-salt", name)) return 0;
            Hen hen;
            if (!hen.ok() || R_FAILED(henOpenPlugin(hen.get(), &name, &plugin))) return 0;   // (not running)
            struct {
                u32 version, result;
                u64 runningGame, loadedGame;
            } status = {};
            if (R_SUCCEEDED(serviceDispatchOut(&plugin, 0, status)) &&   // GetStatus
                status.version >= 2 && status.runningGame == application && status.loadedGame)
                return status.loadedGame;
            serviceClose(&plugin);
            return 0;
        }
    }

    u64 loadedGame(u64 application) {
        Service plugin = {};
        const u64 game = openLiteSalt(application, plugin);
        if (game) serviceClose(&plugin);
        return game;
    }

    bool loadedBuildId(u64 application, u8 (&id)[32]) {
        std::memset(id, 0, sizeof(id));
        Service plugin = {};
        const u64 game = openLiteSalt(application, plugin);
        if (!game) return false;
        struct {
            u64 game;
            u8  id[32];
        } build = {};
        if (R_SUCCEEDED(serviceDispatchOut(&plugin, 2, build)) && build.game == game)   // GetLoadedBuildId
            std::memcpy(id, build.id, sizeof(id));
        serviceClose(&plugin);
        return true;
    }
}

#endif
