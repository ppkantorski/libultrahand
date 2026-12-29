/********************************************************************************
 * File: json_funcs.cpp
 * Author: ppkantorski
 * Description:
 *   This source file provides functions for working with JSON files in C++ using
 *   the `cJSON` library. It includes a function to read JSON data from a file.
 *
 *   For the latest updates and contributions, visit the project's GitHub repository.
 *   (GitHub Repository: https://github.com/ppkantorski/Ultrahand-Overlay)
 *
 *   Note: Please be aware that this notice cannot be altered or removed. It is a part
 *   of the project's documentation and must remain intact.
 *
 *  Licensed under both GPLv2 and CC-BY-4.0
 *  Copyright (c) 2023-2026 ppkantorski
 ********************************************************************************/

#include "json_funcs.hpp"
#include <dirent.h>
#include <unistd.h>
#include <sys/types.h>
#include <cstring>

// POSIX, hidden by a strict -std=c++ (newlib has them)
extern "C" {
    int fileno(FILE*);
    int ftruncate(int, off_t);
}


namespace ult {

    static std::mutex json_access_mutex;

    // Writes printed JSON text in one unbuffered write. True if all of it was written.
    static bool writeJsonText(const std::string& filePath, const char* text) {
        std::lock_guard<std::mutex> lock(json_access_mutex);
        FILE* file = fopen(filePath.c_str(), "w");
        if (!file) return false;
        setvbuf(file, nullptr, _IONBF, 0);
        const size_t len = std::strlen(text);
        const bool ok = fwrite(text, 1, len, file) == len;
        fclose(file);
        return ok;
    }

    /**
     * @brief Reads JSON data from a file and returns it as a `json_t` object.
     *
     * @param filePath The path to the JSON file.
     * @return A `json_t` object representing the parsed JSON data. Returns `nullptr` on error.
     */
    json_t* readJsonFromFile(const std::string& filePath) {
        std::lock_guard<std::mutex> lock(json_access_mutex);
        
        FILE* file = fopen(filePath.c_str(), "rb");
        if (!file) {
            return nullptr;
        }
        setvbuf(file, nullptr, _IONBF, 0);   // one read straight into the buffer below
    
        // Get file size
        fseek(file, 0, SEEK_END);
        const long fileSize = ftell(file);
        fseek(file, 0, SEEK_SET);
        
        // Check for reasonable file size
        if (fileSize <= 0 || fileSize > 6 * 1024 * 1024) { // 6MB limit
            fclose(file);
            return nullptr;
        }
    
        // +1 for the null terminator; not zero-filled, the read fills it
        std::unique_ptr<char[]> buffer(new char[static_cast<size_t>(fileSize) + 1]);
    
        // Read the file in one operation
        const size_t bytesRead = fread(buffer.get(), 1, static_cast<size_t>(fileSize), file);
        fclose(file);
        
        if (bytesRead != static_cast<size_t>(fileSize)) {
            return nullptr;
        }
        
        // Ensure null termination for cJSON
        buffer[bytesRead] = '\0';
        
        
        // Parse the JSON content - pass buffer directly to avoid string copy
        cJSON* root = cJSON_Parse(buffer.get());
        if (!root) {
            #if USING_LOGGING_DIRECTIVE
            const char* error_ptr = cJSON_GetErrorPtr();
            if (error_ptr) {
                if (!disableLogging)
                    logMessage("JSON parsing error: " + std::string(error_ptr));
            }
            #endif
            return nullptr;
        }
        
        return reinterpret_cast<json_t*>(root);
    }
    
    
    /**
     * @brief Parses a JSON string into a json_t object.
     *
     * This function takes a JSON string as input and parses it into a json_t object using cJSON library's `cJSON_Parse` function.
     * If parsing fails, it logs the error and returns nullptr.
     *
     * @param input The input JSON string to parse.
     * @return A json_t object representing the parsed JSON, or nullptr if parsing fails.
     */
    json_t* stringToJson(const std::string& input) {
        cJSON* jsonObj = cJSON_Parse(input.c_str());
    
        if (!jsonObj) {
            #if USING_LOGGING_DIRECTIVE
            const char* error_ptr = cJSON_GetErrorPtr();
            if (error_ptr != nullptr) {
                if (!disableLogging)
                    logMessage("Failed to parse JSON: " + std::string(error_ptr));
            }
            #endif
            return nullptr; // Return nullptr to indicate failure clearly
        }
    
        return reinterpret_cast<json_t*>(jsonObj);
    }
    
    
    
    
    
    // Function to get a string from a JSON object
    std::string getStringFromJson(const json_t* root, const char* key) {
        const cJSON* croot = reinterpret_cast<const cJSON*>(root);
        const cJSON* value = cJSON_GetObjectItemCaseSensitive(croot, key);
        if (value && cJSON_IsString(value) && value->valuestring) {
            return value->valuestring;
        } else {
            return {}; // Key not found or not a string, return empty string/char*
        }
    }
    
    
    /**
     * @brief Loads a JSON file from the specified path and retrieves a string value for a given key.
     *
     * This function combines the functionality of loading a JSON file and retrieving a string value associated
     * with a given key in a single step.
     *
     * @param filePath The path to the JSON file.
     * @param key The key whose associated string value is to be retrieved.
     * @return A string containing the value associated with the given key, or an empty string if the key is not found.
     */
    std::string getStringFromJsonFile(const std::string& filePath, const std::string& key) {
        // Load JSON from file using a smart pointer
        std::unique_ptr<json_t, JsonDeleter> root(readJsonFromFile(filePath));
        if (!root) {
            #if USING_LOGGING_DIRECTIVE
            logMessage("Failed to load JSON file from path: " + filePath);
            #endif
            return {};
        }
    
        // Retrieve the string value associated with the key
        cJSON* croot = reinterpret_cast<cJSON*>(root.get());
        cJSON* jsonKey = cJSON_GetObjectItemCaseSensitive(croot, key.c_str());
        const char* value = (cJSON_IsString(jsonKey) && jsonKey->valuestring) ? jsonKey->valuestring : nullptr;
    
        // Check if the value was found and return it
        if (value) {
            return std::string(value);
        } else {
            #if USING_LOGGING_DIRECTIVE
            logMessage("Key not found or not a string in JSON: " + key);
            #endif
            return {};
        }
    }


    /**
     * @brief Sets a value in a JSON file, creating the file if it doesn't exist.
     *
     * @param filePath The path to the JSON file.
     * @param key The key to set.
     * @param value The value to set (auto-detected type).
     * @param createIfNotExists Whether to create the file if it doesn't exist.
     * @return true if successful, false otherwise.
     */
    bool setJsonValue(const std::string& filePath, const std::string& key, const std::string& value, bool createIfNotExists) {
        // Try to load existing file
        std::unique_ptr<json_t, JsonDeleter> root(readJsonFromFile(filePath));
        
        cJSON* croot = nullptr;
        
        // If file doesn't exist, create new JSON object if allowed
        if (!root) {
            if (!createIfNotExists) {
                return false;
            }
            croot = cJSON_CreateObject();
            if (!croot) {
                return false;
            }
            root.reset(reinterpret_cast<json_t*>(croot));
        } else {
            croot = reinterpret_cast<cJSON*>(root.get());
        }
    
        // FIXED: Better value type detection
        cJSON* jsonValue = nullptr;
        
        // Remove trimming to preserve leading/trailing spaces for all languages
        // std::string trimmedValue = value;
        // trimmedValue.erase(0, trimmedValue.find_first_not_of(" \t\n\r"));
        // trimmedValue.erase(trimmedValue.find_last_not_of(" \t\n\r") + 1);
    
        if (value.empty()) {
            jsonValue = cJSON_CreateString("");
        } else if (value == "true") {
            jsonValue = cJSON_CreateBool(1);
        } else if (value == "false") {
            jsonValue = cJSON_CreateBool(0);
        } else if (value == "null") {
            jsonValue = cJSON_CreateNull();
        } else {
            // Try parsing as number (integer or float)
            char* endPtr = nullptr;
            errno = 0;
            
            // Try as integer first
            const long longValue = std::strtol(value.c_str(), &endPtr, 10);
            if (endPtr == value.c_str() + value.length() && errno == 0) {
                // Successfully parsed as integer
                jsonValue = cJSON_CreateNumber(static_cast<double>(longValue));
            } else {
                // Try as float
                endPtr = nullptr;
                errno = 0;
                const double doubleValue = std::strtod(value.c_str(), &endPtr);
                if (endPtr == value.c_str() + value.length() && errno == 0) {
                    // Successfully parsed as float
                    jsonValue = cJSON_CreateNumber(doubleValue);
                } else {
                    // Treat as string
                    jsonValue = cJSON_CreateString(value.c_str());
                }
            }
        }
    
        if (!jsonValue) {
            return false;
        }
    
        // Delete existing item if it exists
        cJSON_DeleteItemFromObject(croot, key.c_str());
        
        // Add the new value
        cJSON_AddItemToObject(croot, key.c_str(), jsonValue);
    
        // Save to file with formatted output for better readability
        char* jsonString = cJSON_Print(croot); // Use formatted output instead of PrintUnformatted
        if (!jsonString) {
            return false;
        }
        
        const bool success = writeJsonText(filePath, jsonString);
        cJSON_free(jsonString);
        return success;
    }

    /**
     * @brief Renames a key in a JSON file.
     *
     * @param filePath The path to the JSON file.
     * @param oldKey The current key name.
     * @param newKey The new key name.
     * @return true if successful, false otherwise.
     */
    bool renameJsonKey(const std::string& filePath, const std::string& oldKey, const std::string& newKey) {
        // Try to load existing file
        std::unique_ptr<json_t, JsonDeleter> root(readJsonFromFile(filePath));
        
        if (!root) {
            return false;
        }
        
        cJSON* croot = reinterpret_cast<cJSON*>(root.get());
    
        // Check if old key exists
        cJSON* value = cJSON_GetObjectItemCaseSensitive(croot, oldKey.c_str());
        if (!value) {
            return false;
        }
    
        // Detach the value from the object
        cJSON_DetachItemFromObject(croot, oldKey.c_str());
        
        // Add it back with the new key
        cJSON_AddItemToObject(croot, newKey.c_str(), value);
    
        // Save to file
        char* jsonString = cJSON_Print(croot); // Use formatted output
        if (!jsonString) {
            return false;
        }
    
        const bool success = writeJsonText(filePath, jsonString);
        cJSON_free(jsonString);
        return success;
    }

    void pushNotificationJson(const std::string& appID, const std::string& text, size_t fontSize) {
        u64 tick = armGetSystemTick();
        std::string filename = appID + "-" + std::to_string(tick) + ".notify"; // priority 20 default
        
        // Build full path
        const std::string fullPath = NOTIFICATIONS_PATH + filename;
        
        // Create JSON object
        cJSON* notif = cJSON_CreateObject();
        if (!notif) return;
        
        cJSON_AddStringToObject(notif, "text", text.c_str());
        cJSON_AddNumberToObject(notif, "font_size", static_cast<double>(fontSize));
        
        // Serialize JSON
        char* rendered = cJSON_PrintUnformatted(notif);
        if (!rendered) {
            cJSON_Delete(notif);
            return;
        }
        
        // Write to file (C-style)
        FILE* file = fopen(fullPath.c_str(), "wb");
        if (file) {
            fwrite(rendered, 1, strlen(rendered), file);
            fclose(file);
        }
        
        cJSON_free(rendered);
        cJSON_Delete(notif);
    }

    // ── LiveNotification ──────────────────────────────────────────────────────────────

    LiveNotification::LiveNotification(std::string appID, std::string title, size_t fontSize,
                                       u32 finalDurationMs, bool scroll)
        : appID_(std::move(appID)), title_(std::move(title)), fontSize_(fontSize),
          durationMs_(finalDurationMs), scroll_(scroll) {}

    LiveNotification::~LiveNotification() {
        if (!finished_) cancel();
    }

    std::string LiveNotification::makeJson(const std::string& text, bool live, bool silent) const {
        cJSON* n = cJSON_CreateObject();
        if (!n) return {};
        if (!title_.empty()) cJSON_AddStringToObject(n, "title", title_.c_str());
        cJSON_AddStringToObject(n, "text", text.c_str());
        cJSON_AddNumberToObject(n, "font_size", static_cast<double>(fontSize_));
        cJSON_AddNumberToObject(n, "duration", static_cast<double>(durationMs_));
        cJSON_AddBoolToObject(n, "update", live);
        if (scroll_) cJSON_AddBoolToObject(n, "scroll", true);
        if (silent)  cJSON_AddBoolToObject(n, "silent", true);
        char* rendered = cJSON_PrintUnformatted(n);
        std::string out = rendered ? rendered : "";
        if (rendered) cJSON_free(rendered);
        cJSON_Delete(n);
        return out;
    }

    // Written under another name, then renamed, so Ultrahand never reads half a file; named
    // <appID>-<system tick>.notify (Ultrahand reads the tick to tell a fresh one).
    bool LiveNotification::post(const std::string& json) {
        static u64 s_lastTick = 0;
        u64 tick = armGetSystemTick();
        if (tick <= s_lastTick) tick = s_lastTick + 1;
        s_lastTick = tick;
        const std::string base = NOTIFICATIONS_PATH + appID_ + "-" + std::to_string(tick);
        const std::string tmp  = base + ".tmp";
        const std::string path = base + ".notify";
        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f) return false;
        const bool ok = fwrite(json.data(), 1, json.size(), f) == json.size();
        fclose(f);
        if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
            remove(tmp.c_str());
            return false;
        }
        path_ = path;
        return true;
    }

    // In place. r+ writes no further than the file's end, so its size is set first. When it
    // won't open: still listed in its folder (not stat: fs opens the file for that too), it
    // is being read (only one process can have it open while it is written): Busy.
    LiveNotification::Written LiveNotification::rewrite(const std::string& json) const {
        FILE* f = fopen(path_.c_str(), "r+b");
        if (!f) {
            const size_t slash = path_.rfind('/');
            bool listed = false;
            if (DIR* d = opendir(path_.substr(0, slash + 1).c_str())) {
                const char* name = path_.c_str() + slash + 1;
                while (const struct dirent* e = readdir(d))
                    if (strcmp(e->d_name, name) == 0) { listed = true; break; }
                closedir(d);
            }
            return listed ? Written::Busy : Written::Gone;
        }
        setvbuf(f, nullptr, _IONBF, 0);
        if (ftruncate(fileno(f), static_cast<off_t>(json.size())) == 0)
            fwrite(json.data(), 1, json.size(), f);
        fclose(f);
        return Written::Yes;
    }

    bool LiveNotification::update(const std::string& text) {
        if (gone_ || finished_ || text.empty()) return false;
        if (text == lastText_) return true;
        const std::string json = makeJson(text, true, true);
        if (json.empty()) return true;
        if (path_.empty()) {
            if (!post(json)) return true;   // (not written: tried again next time)
        } else {
            const Written w = rewrite(json);
            if (w == Written::Gone) { gone_ = true; return false; }
            if (w == Written::Busy) return true;   // (lastText_ kept: written next time)
        }
        lastText_ = text;
        return true;
    }

    bool LiveNotification::finish(const std::string& text, bool sound) {
        if (finished_ || text.empty()) return false;
        finished_ = true;
        const std::string json = makeJson(text, false, !sound);
        if (path_.empty() || gone_) {
            // Never shown, or dismissed: the last text as a notification of its own
            if (json.empty()) return false;
            path_.clear();
            return post(json);
        }
        Written w = rewrite(json);
        for (int tries = 0; w == Written::Busy && tries < 10; ++tries) {
            svcSleepThread(30'000'000);   // (Ultrahand reads it in a moment)
            w = rewrite(json);
        }
        if (w == Written::Yes) return true;
        if (w == Written::Busy) remove(path_.c_str());
        path_.clear();
        return post(json);
    }

    void LiveNotification::cancel() {
        if (!path_.empty() && !gone_) remove(path_.c_str());
        gone_ = true;
        finished_ = true;
    }
}