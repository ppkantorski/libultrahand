/********************************************************************************
 * File: json_funcs.hpp
 * Author: ppkantorski
 * Description:
 *   This header file provides functions for working with JSON files in C++ using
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

#pragma once

#include <stdio.h>
#include <string>
#include <cJSON.h>
#include "string_funcs.hpp"
#include <switch.h>

namespace ult {
    // Define json_t as an opaque type to maintain API compatibility
    typedef void json_t;
    
    // Define a custom deleter for json_t*
    struct JsonDeleter {
        void operator()(json_t* json) const {
            if (json) {
                cJSON_Delete(reinterpret_cast<cJSON*>(json));
            }
        }
    };
    
    
    /**
     * @brief Reads JSON data from a file and returns it as a `json_t` object.
     *
     * @param filePath The path to the JSON file.
     * @return A `json_t` object representing the parsed JSON data. Returns `nullptr` on error.
     */
    json_t* readJsonFromFile(const std::string& filePath);
    
    
    /**
     * @brief Parses a JSON string into a json_t object.
     *
     * This function takes a JSON string as input and parses it into a json_t object using cJSON library's `cJSON_Parse` function.
     * If parsing fails, it logs the error and returns nullptr.
     *
     * @param input The input JSON string to parse.
     * @return A json_t object representing the parsed JSON, or nullptr if parsing fails.
     */
    json_t* stringToJson(const std::string& input);
    
    
    // Function to get a string from a JSON object
    std::string getStringFromJson(const json_t* root, const char* key);
    
    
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
    std::string getStringFromJsonFile(const std::string& filePath, const std::string& key);
    
    
    /**
     * @brief Sets a value in a JSON file, creating the file if it doesn't exist.
     *
     * @param filePath The path to the JSON file.
     * @param key The key to set.
     * @param value The value to set (auto-detected type).
     * @param createIfNotExists Whether to create the file if it doesn't exist.
     * @return true if successful, false otherwise.
     */
    bool setJsonValue(const std::string& filePath, const std::string& key, const std::string& value, bool createIfNotExists = false);


    /**
     * @brief Renames a key in a JSON file.
     *
     * @param filePath The path to the JSON file.
     * @param oldKey The current key name.
     * @param newKey The new key name.
     * @return true if successful, false otherwise.
     */
    bool renameJsonKey(const std::string& filePath, const std::string& oldKey, const std::string& newKey);


    void pushNotificationJson(const std::string& appID, const std::string& text, size_t fontSize=28);

    /**
     * @brief A live notification kept in a .notify file ("update": true): shown by whichever
     * libultrahand overlay is running, carried on from one overlay to the next, changed in
     * place, with no time-out while live. Works from any process with the SD card (an
     * overlay, a sysmodule, an app). See NOTIFICATIONS.md.
     *
     *   ult::LiveNotification n("MyApp", "MyApp");
     *   n.update("Downloading · 0%");        // shown (the first call posts it)
     *   n.update("Downloading · 42%");       // changed in place (call it at most ~3 times a second)
     *   n.finish("Download complete");       // its last text; then it times out, with the sound
     *
     * update returns false once the user has dismissed it: stop updating then. Destroyed
     * while still live (neither finished nor cancelled), it is taken down.
     */
    class LiveNotification {
    public:
        /// appID: names the icon (assets/notifications/<appID>.rgba) and the mute flag; no '-'.
        explicit LiveNotification(std::string appID, std::string title = {}, size_t fontSize = 26,
                                  u32 finalDurationMs = 4000, bool scroll = true);
        ~LiveNotification();
        LiveNotification(const LiveNotification&) = delete;
        LiveNotification& operator=(const LiveNotification&) = delete;

        bool update(const std::string& text);
        bool finish(const std::string& text, bool sound = true);
        void cancel();
        [[nodiscard]] bool shown() const { return !path_.empty() && !gone_; }

    private:
        enum class Written { Yes, Busy, Gone };
        std::string makeJson(const std::string& text, bool live, bool silent) const;
        bool post(const std::string& json);
        Written rewrite(const std::string& json) const;

        std::string appID_, title_, path_, lastText_;
        size_t fontSize_;
        u32 durationMs_;
        bool scroll_;
        bool gone_ = false;
        bool finished_ = false;
    };
}