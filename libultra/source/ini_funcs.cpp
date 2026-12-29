/********************************************************************************
 * File: ini_funcs.cpp
 * Author: ppkantorski
 * Description:
 *   This source file implements the functions declared in ini_funcs.hpp.
 *   These functions provide support for working with INI (Initialization) files
 *   in C++. Functionality includes reading and parsing INI files, editing values,
 *   and cleaning formatting to ensure consistent structure.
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

#include <ini_funcs.hpp>

namespace ult {
    std::atomic<unsigned int> iniWriteEpoch{0};

    // Thread safety infrastructure
    namespace {
        // Declared right after a writer's lock: counts the write once it is on the card.
        struct IniWriteMark { ~IniWriteMark() { iniWriteEpoch.fetch_add(1, std::memory_order_acq_rel); } };

        std::unordered_map<std::string, std::shared_ptr<std::shared_mutex>> fileMutexMap;
        std::mutex mapMutex;
        
        std::shared_ptr<std::shared_mutex> getFileMutex(const std::string& filePath) {
            std::lock_guard<std::mutex> lock(mapMutex);
            auto it = fileMutexMap.find(filePath);
            if (it == fileMutexMap.end()) {
                auto mutex = std::make_shared<std::shared_mutex>();
                fileMutexMap[filePath] = mutex;
                return mutex;
            }
            return it->second;
        }

        // "key=value\n"
        void appendKeyValue(std::string& out, const std::string& key, const std::string& value) {
            out += key;
            out += '=';
            out += value;
            out += '\n';
        }

        // Writes a whole INI file. An existing file that is not getting shorter is overwritten
        // in place instead of with "w" (truncate to 0, then allocate storage again while
        // writing): fewer SD metadata updates for the same bytes. A shorter or new file is
        // written with "w". Caller holds the file's lock.
        void writeIniContent(const std::string& filePath, const std::string& content) {
            FILE* file = fopen(filePath.c_str(), "r+");
            if (file) {
                long oldSize = -1;
                if (fseek(file, 0, SEEK_END) == 0) oldSize = ftell(file);
                if (oldSize < 0 || oldSize > static_cast<long>(content.size()) || fseek(file, 0, SEEK_SET) != 0) {
                    fclose(file);
                    file = nullptr;
                }
            }
            if (!file) file = fopen(filePath.c_str(), "w");
            if (!file) return;
            setvbuf(file, nullptr, _IONBF, 0);   // one write of the whole content
            if (!content.empty()) fwrite(content.data(), 1, content.size(), file);
            fclose(file);
        }
    }

    /**
     * @brief Clears unused file mutexes from memory.
     * WARNING: Only call this when you're certain NO threads are accessing INI files!
     * Best used during application shutdown or maintenance periods.
     */
    void clearIniMutexCache() {
        std::lock_guard<std::mutex> lock(mapMutex);
        fileMutexMap.clear();
    }


    /**
     * @brief Retrieves the package header information from an INI file.
     *
     * This function parses an INI file and extracts the package header information.
     *
     * @param filePath The path to the INI file.
     * @return The package header structure.
     */
    PackageHeader::PackageHeader() = default;

    PackageHeader getPackageHeaderFromIni(const std::string& filePath) {
        auto fileMutex = getFileMutex(filePath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);

        PackageHeader packageHeader;
        
        FILE* file = fopen(filePath.c_str(), "r");
        if (!file) {
            return packageHeader;
        }
        
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        std::string line;
    
        // Field prefixes paired with their target members. A plain array avoids
        // instantiating std::map<std::string_view, std::string*> (smaller code, no
        // per-call heap nodes); each line matches at most one prefix so order is moot.
        const std::pair<std::string_view, std::string*> fieldMap[] = {
            {";title=", &packageHeader.title},
            {";display_title=", &packageHeader.display_title},
            {";version=", &packageHeader.version},
            {";creator=", &packageHeader.creator},
            {";about=", &packageHeader.about},
            {";credits=", &packageHeader.credits},
            {";color=", &packageHeader.color},
            {";show_version=", &packageHeader.show_version},
            {";show_widget=", &packageHeader.show_widget},
            {";system=", &packageHeader.system}
        };
        
        int fieldsFound = 0;
        bool inHeader = true;
        const int totalFields = static_cast<int>(sizeof(fieldMap) / sizeof(fieldMap[0]));
        
        size_t startPos, endPos, first, last;
        std::string value;

        size_t len;
        while (fgets(buffer, 1024, file) && fieldsFound < totalFields) {
            // Reuse line string capacity instead of creating new string
            line.assign(buffer);
            
            // Remove newlines efficiently
            len = line.length();
            if (len > 0 && line[len-1] == '\n') {
                line.pop_back();
                --len;
                if (len > 0 && line[len-1] == '\r') {
                    line.pop_back();
                }
            }
            
            // ;system= belongs to the header only: past the first section it is a
            // command's own option
            if (!line.empty() && line[0] == '[') {
                inHeader = false;
            }

            // Skip empty lines and non-comment lines
            if (line.empty() || line[0] != ';') {
                line.clear(); // Clear to reuse capacity
                continue;
            }
            
            // Process each prefix in the map
            for (const auto& [prefix, field] : fieldMap) {
                if (line.compare(0, prefix.length(), prefix) == 0) {
                    if (field == &packageHeader.system && !inHeader) {
                        break;
                    }
                    startPos = prefix.length();
                    endPos = line.find_first_of(";\r\n", startPos);
                    if (endPos == std::string::npos) {
                        endPos = line.length();
                    }
                    
                    // Extract value directly, reusing value string capacity
                    value.assign(line, startPos, endPos - startPos);
                    
                    // Trim whitespace efficiently
                    first = value.find_first_not_of(" \t");
                    if (first == std::string::npos) {
                        value.clear();
                    } else {
                        last = value.find_last_not_of(" \t");
                        if (first != 0 || last != value.length() - 1) {
                            value.assign(value, first, last - first + 1);
                        }
                    }
                    
                    // Remove quotes efficiently
                    if (value.length() >= 2 && 
                        ((value.front() == '"' && value.back() == '"') ||
                         (value.front() == '\'' && value.back() == '\''))) {
                        value.assign(value, 1, value.length() - 2);
                    }
                    
                    *field = std::move(value);
                    fieldsFound++;
                    
                    // Clear strings to reuse capacity
                    value.clear();
                    break;
                }
            }
            
            // Clear line to reuse capacity
            line.clear();
        }
        
        fclose(file);
    
        return packageHeader;
    }

    
    
    /**
     * @brief Splits a string into a vector of substrings using a specified delimiter.
     *
     * This function splits a given string into multiple substrings based on the specified delimiter.
     *
     * @param str The input string to be split.
     * @param delim The delimiter character used for splitting.
     * @return A vector of substrings obtained by splitting the input string.
     */
    std::vector<std::string> split(const std::string& str, char delim) {
        std::vector<std::string> out;
        
        if (str.empty()) return out;
        
        const char* data = str.data();
        const char* end = data + str.size();
        const char* start = data;
        
        while (const char* pos = static_cast<const char*>(std::memchr(start, delim, end - start))) {
            out.emplace_back(start, pos);
            start = pos + 1;
        }
        out.emplace_back(start, end);
        
        return out;
    }
    
    
    /**
     * @brief Parses an INI-formatted string into a map of sections and key-value pairs.
     *
     * This function parses an INI-formatted string and organizes the data into a map,
     * where sections are keys and key-value pairs are stored within each section.
     *
     * @param str The INI-formatted string to parse.
     * @return A map representing the parsed INI data.
     */
    std::map<std::string, std::map<std::string, std::string>> parseIni(const std::string &str) {
        std::map<std::string, std::map<std::string, std::string>> iniData;
        std::string lastHeader;
        lastHeader.reserve(64);
        
        const char* lineStart = str.c_str();
        const char* lineEnd;
        const char* strEnd = lineStart + str.size();
        
        auto isWhitespace = [](char c) {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
        };
        
        while (lineStart < strEnd) {
            // Find line end
            lineEnd = lineStart;
            while (lineEnd < strEnd && *lineEnd != '\n') {
                lineEnd++;
            }
            
            // Trim whitespace from start
            while (lineStart < lineEnd && isWhitespace(*lineStart)) {
                lineStart++;
            }
            
            // Trim whitespace from end
            while (lineEnd > lineStart && isWhitespace(*(lineEnd-1))) {
                lineEnd--;
            }
            
            size_t lineLen = lineEnd - lineStart;
            
            // Skip empty lines and comments
            if (lineLen > 0 && *lineStart != '#') {
                if (*lineStart == '[' && *(lineEnd-1) == ']') {
                    // Section header
                    lastHeader.assign(lineStart + 1, lineEnd - 1);
                    iniData[lastHeader]; // Ensure section exists
                } else if (!lastHeader.empty()) {
                    // Key=value pair
                    const char* eqPos = lineStart;
                    while (eqPos < lineEnd && *eqPos != '=') {
                        eqPos++;
                    }
                    
                    if (eqPos < lineEnd) {
                        // Trim key
                        const char* keyStart = lineStart;
                        const char* keyEnd = eqPos;
                        while (keyStart < keyEnd && isWhitespace(*keyStart)) keyStart++;
                        while (keyEnd > keyStart && isWhitespace(*(keyEnd-1))) keyEnd--;
                        
                        // Trim value
                        const char* valStart = eqPos + 1;
                        const char* valEnd = lineEnd;
                        while (valStart < valEnd && isWhitespace(*valStart)) valStart++;
                        while (valEnd > valStart && isWhitespace(*(valEnd-1))) valEnd--;
                        
                        iniData[lastHeader].emplace(
                            std::string(keyStart, keyEnd),
                            std::string(valStart, valEnd)
                        );
                    }
                }
            }
            
            // Move to next line
            lineStart = lineEnd;
            if (lineStart < strEnd && *lineStart == '\n') {
                lineStart++;
            }
        }
        
        return iniData;
    }
    
    
    /**
     * @brief Parses an INI file and returns its content as a map of sections and key-value pairs.
     *
     * This function reads the contents of an INI file located at the specified path,
     * parses it into a map structure, where section names are keys and key-value pairs
     * are stored within each section.
     *
     * @param configIniPath The path to the INI file to be parsed.
     * @return A map representing the parsed INI data.
     */
    std::map<std::string, std::map<std::string, std::string>> getParsedDataFromIniFile(const std::string& configIniPath) {
        auto fileMutex = getFileMutex(configIniPath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);
    
        std::map<std::string, std::map<std::string, std::string>> parsedData;
        
        FILE* file = fopen(configIniPath.c_str(), "r");
        if (!file) {
            return parsedData;
        }
        
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        
        std::map<std::string, std::string>* currentSectionMap = nullptr;
        
        while (fgets(buffer, 1024, file)) {
            size_t len = strlen(buffer);
            
            if (len > 0 && buffer[len-1] == '\n') {
                if (--len > 0 && buffer[len-1] == '\r') --len;
            }
            
            if (len == 0) continue;
            
            const char* start = buffer;
            const char* end = buffer + len;
            
            while (start < end && (*start == ' ' || *start == '\t')) ++start;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) --end;
            
            if (start >= end) continue;
            
            if (*start == '[' && end[-1] == ']') {
                if (end - start > 2) {
                    currentSectionMap = &parsedData[std::string(start + 1, end - 1)];
                }
            } else if (currentSectionMap) {
                const char* eq = start;
                while (eq < end && *eq != '=') ++eq;
                
                if (eq < end) {
                    const char* key_end = eq;
                    while (key_end > start && (key_end[-1] == ' ' || key_end[-1] == '\t')) --key_end;
                    
                    if (key_end > start) {
                        const char* val_start = eq + 1;
                        while (val_start < end && (*val_start == ' ' || *val_start == '\t')) ++val_start;
                        
                        currentSectionMap->emplace(
                            std::piecewise_construct,
                            std::forward_as_tuple(start, key_end),
                            std::forward_as_tuple(val_start, end)
                        );
                    }
                }
            }
        }
    
        fclose(file);
    
        return parsedData;
    }
    
        
    
    /**
     * @brief Parses an INI file and retrieves key-value pairs from a specific section.
     *
     * This function reads the contents of an INI file located at the specified path,
     * and returns the key-value pairs within a specific section. Lines starting with
     * # or ; are treated as comments and ignored.
     *
     * @param configIniPath The path to the INI file to be parsed.
     * @param sectionName The name of the section to retrieve key-value pairs from.
     * @return A map representing the key-value pairs in the specified section.
     */
    std::map<std::string, std::string> getKeyValuePairsFromSection(const std::string& configIniPath, const std::string& sectionName) {
        auto fileMutex = getFileMutex(configIniPath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);
    
        std::map<std::string, std::string> sectionData;
    
        
        FILE* file = fopen(configIniPath.c_str(), "r");
        if (!file) {
            return sectionData;
        }
        
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        std::string line;
        //line.reserve(256);
        
        std::string key, value;   // (no reserve: short ones stay in the strings' own storage when moved into the map)
        
        bool inTargetSection = false;
        size_t len, delimiterPos;
    
        while (fgets(buffer, 1024, file)) {
            // Remove newline characters
            len = strlen(buffer);
            if (len > 0 && buffer[len-1] == '\n') {
                buffer[--len] = '\0';
                if (len > 0 && buffer[len-1] == '\r') {
                    buffer[--len] = '\0';
                }
            }
            
            line.assign(buffer);
            trim(line);
            
            if (line.empty()) continue;
            
            // Skip comment lines
            if (line[0] == '#' || line[0] == ';') continue;
            
            if (line[0] == '[' && line.back() == ']') {
                // Compare section directly without extraction
                inTargetSection = (line.size() - 2 == sectionName.size() && 
                                 line.compare(1, line.size() - 2, sectionName) == 0);
                
                if (!inTargetSection && !sectionData.empty()) {
                    break;
                }
            } else if (inTargetSection) {
                delimiterPos = line.find('=');
                if (delimiterPos != std::string::npos) {
                    key.assign(line, 0, delimiterPos);
                    trim(key);
                    value.assign(line, delimiterPos + 1, std::string::npos);
                    trim(value);
                    sectionData[std::move(key)] = std::move(value);
                }
            }
        }
        
        fclose(file);
    
        return sectionData;
    }
    
    
    /**
     * @brief Parses sections from an INI file and returns them as a list of strings.
     *
     * This function reads an INI file and extracts the section names from it.
     *
     * @param filePath The path to the INI file.
     * @return A vector of section names.
     */
    std::vector<std::string> parseSectionsFromIni(const std::string& filePath) {
        auto fileMutex = getFileMutex(filePath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);

        std::vector<std::string> sections;
    
        
        FILE* file = fopen(filePath.c_str(), "r");
        if (!file) {
            return sections;
        }
    
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        std::string line;
        //line.reserve(1024); // Add reservation for efficiency
        
        size_t len;
        std::string sectionName;
        while (fgets(buffer, 1024, file)) {
            // CRITICAL FIX: Remove newlines from fgets
            len = strlen(buffer);
            if (len > 0 && buffer[len-1] == '\n') {
                buffer[len-1] = '\0';
                if (len > 1 && buffer[len-2] == '\r') {
                    buffer[len-2] = '\0';
                }
            }
            
            line.assign(buffer); // More efficient than string constructor
            trim(line);
            
            // Check if the line contains a section header
            if (!line.empty() && line.front() == '[' && line.back() == ']') {
                sectionName.assign(line, 1, line.size() - 2); // More efficient
                sections.push_back(std::move(sectionName)); // Move for efficiency
            }

            // Clear string to reuse capacity
            line.clear();
        }
    
        fclose(file);
    
        return sections;
    }
    
    /**
     * @brief Returns INI section names for ini_file_source (single path or wildcard merge).
     *
     * Single-file paths use parseSectionsFromIni unchanged. Wildcard paths enumerate matching
     * files and merge section names (skips empty, deduplicates by first occurrence).
     *
     * The append overload writes into an existing vector, enabling chained ini_file_source
     * declarations to accumulate sections with cross-call deduplication (first occurrence wins).
     */
    void parseSectionsFromIniPattern(const std::string& iniPathPattern, std::vector<std::string>& out, size_t maxItemsLimit) {
        const auto appendDeduped = [&](std::vector<std::string> sections) {
            for (auto& sectionName : sections) {
                if (!sectionName.empty() &&
                    std::find(out.begin(), out.end(), sectionName) == out.end()) {
                    out.push_back(std::move(sectionName));
                }
            }
        };

        if (iniPathPattern.find('*') == std::string::npos) {
            appendDeduped(parseSectionsFromIni(iniPathPattern));
            return;
        }

        for (const auto& filePath : getFilesListByWildcards(iniPathPattern, maxItemsLimit)) {
            appendDeduped(parseSectionsFromIni(filePath));
        }
    }

    std::vector<std::string> parseSectionsFromIniPattern(const std::string& iniPathPattern, size_t maxItemsLimit) {
        std::vector<std::string> out;
        parseSectionsFromIniPattern(iniPathPattern, out, maxItemsLimit);
        return out;
    }
    
    /**
     * @brief Parses a specific value from a section and key in an INI file.
     *
     * @param filePath The path to the INI file.
     * @param sectionName The name of the section containing the desired key.
     * @param keyName The name of the key whose value is to be retrieved.
     * @return The value as a string, or an empty string if the key or section isn't found.
     */
    std::string parseValueFromIniSection(const std::string& filePath, const std::string& sectionName, const std::string& keyName) {
        auto fileMutex = getFileMutex(filePath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);
    
        std::string value;
        
        FILE* file = fopen(filePath.c_str(), "r");
        if (!file) {
            return value;
        }
        
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        bool inTargetSection = false;
        
        while (fgets(buffer, 1024, file)) {
            size_t len = strlen(buffer);
            
            // Strip trailing newline/carriage return
            if (len > 0 && buffer[len-1] == '\n') {
                if (--len > 0 && buffer[len-1] == '\r') --len;
            }
            
            if (len == 0) continue;
            
            // Trim whitespace
            const char* start = buffer;
            const char* end = buffer + len;
            
            while (start < end && (*start == ' ' || *start == '\t')) ++start;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) --end;
            
            if (start >= end) continue;
            
            // Section header
            if (*start == '[' && end[-1] == ']') {
                if (end - start > 2) {
                    // Compare directly without constructing string
                    const size_t sectionLen = end - start - 2;
                    // (no early exit after the section: a later section of the same name counts too)
                    inTargetSection = (sectionLen == sectionName.length() && 
                                       std::memcmp(start + 1, sectionName.data(), sectionLen) == 0);
                }
            } else if (inTargetSection) {
                // Find '=' delimiter
                const char* eq = start;
                while (eq < end && *eq != '=') ++eq;
                
                if (eq < end) {
                    // Trim key
                    const char* key_end = eq;
                    while (key_end > start && (key_end[-1] == ' ' || key_end[-1] == '\t')) --key_end;
                    
                    if (key_end > start) {
                        const size_t keyLen = key_end - start;
                        
                        // Compare directly without constructing string
                        if (keyLen == keyName.length() && std::memcmp(start, keyName.data(), keyLen) == 0) {
                            // Trim value
                            const char* val_start = eq + 1;
                            while (val_start < end && (*val_start == ' ' || *val_start == '\t')) ++val_start;
                            
                            value.assign(val_start, end);
                            break; // Found it, exit immediately
                        }
                    }
                }
            }
        }
    
        fclose(file);
    
        return value;
    }
        
    /**
     * @brief Cleans the formatting of an INI file by removing empty lines and standardizing section formatting.
     *
     * This function takes an INI file located at the specified path, removes empty lines,
     * and standardizes the formatting of sections by ensuring that there is a newline
     * between each section's closing ']' and the next section's opening '['.
     *
     * @param filePath The path to the INI file to be cleaned.
     */
    void cleanIniFormatting(const std::string& filePath) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        const std::string tempPath = filePath + ".tmp";
        
        FILE* inputFile = fopen(filePath.c_str(), "r");
        if (!inputFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to open the input file: " + filePath);
            #endif
            return;
        }
    
        FILE* outputFile = fopen(tempPath.c_str(), "w");
        if (!outputFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to create the output file: " + tempPath);
            #endif
            fclose(inputFile);
            return;
        }
    
        // Declare all variables outside the loop
        auto linePtr = std::make_unique<char[]>(1024);
        char* line = linePtr.get();
        std::string lineStr;
        
        bool isNewSection = false;
        bool isSection = false;
        size_t len = 0;
        
        while (fgets(line, 1024, inputFile)) {
            // Efficient newline removal
            len = strlen(line);
            if (len > 0 && line[len-1] == '\n') {
                line[len-1] = '\0';
                if (len > 1 && line[len-2] == '\r') {
                    line[len-2] = '\0';
                }
            }
            
            lineStr.assign(line);
            trim(lineStr);
    
            if (!lineStr.empty()) {
                isSection = (lineStr[0] == '[' && lineStr.back() == ']');
                
                if (isSection) {
                    if (isNewSection) {
                        fputc('\n', outputFile);
                    }
                    isNewSection = true;
                }
                
                fputs(lineStr.c_str(), outputFile);
                fputc('\n', outputFile);
            }
            // Clear string to reuse capacity
            lineStr.clear();
        }
    
        fclose(inputFile);
        fclose(outputFile);
    
        // Replace the original file with the temp file with error checking
        if (std::remove(filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to delete the original file: " + filePath);
            #endif
            // Clean up temp file on error
            std::remove(tempPath.c_str());
            return;
        }
    
        if (std::rename(tempPath.c_str(), filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to rename the temporary file: " + tempPath);
            #endif
        }
    }

    
    /**
     * @brief Modifies or creates an INI file by adding or updating key-value pairs in the specified section.
     *
     * This function attempts to open the specified INI file for reading. If the file doesn't exist,
     * it creates a new file and adds the specified section and key-value pair. If the file exists,
     * it reads its contents, modifies or adds the key-value pair in the specified section, and saves
     * the changes back to the original file.
     *
     * @param fileToEdit      The path to the INI file to be modified or created.
     * @param desiredSection  The name of the section in which the key-value pair should be added or updated.
     * @param desiredKey      The key for the key-value pair to be added or updated.
     * @param desiredValue    The new value for the key-value pair.
     * @param desiredNewKey   (Optional) If provided, the function will rename the key while preserving the original value.
     * @param comment         An optional comment to be added (not currently implemented).
     */
    void setIniFile(const std::string& fileToEdit, const std::string& desiredSection, const std::string& desiredKey, const std::string& desiredValue, const std::string& desiredNewKey, const std::string& comment) {
        auto fileMutex = getFileMutex(fileToEdit);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        FILE* configFile = fopen(fileToEdit.c_str(), "r");
        if (!configFile) {
            createDirectory(getParentDirFromPath(fileToEdit));
            configFile = fopen(fileToEdit.c_str(), "w"); // Create a new file if it doesn't exist
            if (configFile) {
                fputSection(configFile, desiredSection);
                fputKeyValue(configFile, desiredKey, desiredValue);
                fclose(configFile);
            }
            return;
        }
    
        std::string buffer;   // the new file
        auto linePtr = std::make_unique<char[]>(1024);
        char* line = linePtr.get();
        bool sectionFound = false;
        bool keyFound = false;
        bool firstSection = true;  // Flag to control new line before first section
        std::string currentSection;
        std::string lineStr;
        std::string key;
        
        size_t delimiterPos;
        size_t len;
        const char* start;
        const char* end;
        
        size_t key_start, key_end;
        while (fgets(line, 1024, configFile)) {
            // More efficient newline removal
            len = strlen(line);
            if (len > 0 && line[len-1] == '\n') {
                line[len-1] = '\0';
                --len;
                if (len > 0 && line[len-1] == '\r') {
                    line[len-1] = '\0';
                    --len;
                }
            }
            
            // Early exit for empty lines
            if (len == 0) continue;
            
            // Manual trim for better performance
            start = line;
            while (*start == ' ' || *start == '\t') ++start;
            
            end = line + len - 1;
            while (end >= start && (*end == ' ' || *end == '\t')) --end;
            
            // Early exit for whitespace-only lines
            if (end < start) continue;
            
            // Calculate trimmed length
            len = end - start + 1;
            lineStr.assign(start, len);
    
            if (lineStr[0] == '[' && lineStr.back() == ']') {
                if (sectionFound && !keyFound) {
                    appendKeyValue(buffer, desiredKey, desiredValue);  // Add missing key-value pair
                    keyFound = true;
                }
                if (!firstSection) {
                    buffer += '\n';  // Add a newline before the start of a new section
                }
                currentSection.assign(lineStr, 1, lineStr.size() - 2);
                sectionFound = (currentSection == desiredSection);
                buffer += lineStr;
                buffer += '\n';
                firstSection = false;

                // Clear strings to reuse capacity
                lineStr.clear();
                currentSection.clear();
                continue;
            }
    
            if (sectionFound && !keyFound) {
                delimiterPos = lineStr.find('=');
                if (delimiterPos != std::string::npos) {
                    // Extract and trim key manually for better performance
                    key_start = 0;
                    key_end = delimiterPos - 1;
                    
                    // Find start of key (skip leading whitespace)
                    while (key_start < delimiterPos && (lineStr[key_start] == ' ' || lineStr[key_start] == '\t')) {
                        ++key_start;
                    }
                    
                    // Find end of key (skip trailing whitespace)
                    while (key_end > key_start && (lineStr[key_end] == ' ' || lineStr[key_end] == '\t')) {
                        --key_end;
                    }
                    
                    if (key_end >= key_start) {
                        key.assign(lineStr, key_start, key_end - key_start + 1);
                        
                        if (key == desiredKey) {
                            keyFound = true;
                            // Build the replacement line more efficiently
                            lineStr.assign(desiredNewKey.empty() ? desiredKey : desiredNewKey);
                            lineStr += '=';
                            lineStr += desiredValue;
                        }
                    }
                }
            }
    
            buffer += lineStr;
            buffer += '\n';

            // Clear strings to reuse capacity
            lineStr.clear();
            key.clear();
        }
    
        if (!sectionFound && !keyFound) {
            if (!firstSection) buffer += '\n';  // Ensure newline before adding a new section, unless it's the first section
            buffer += '[';
            buffer += desiredSection;
            buffer += "]\n";
            appendKeyValue(buffer, desiredKey, desiredValue);
        } else if (!keyFound) {
            appendKeyValue(buffer, desiredKey, desiredValue);
        }
    
        fclose(configFile);
        writeIniContent(fileToEdit, buffer);
    }
    
    
    /**
     * @brief Sets the value of a key in an INI file within the specified section and cleans the formatting.
     *
     * This function sets the value of the specified key within the given section of the INI file.
     * If the key or section does not exist, it creates them. After updating the INI file,
     * it cleans the formatting to ensure proper INI file structure.
     *
     * @param fileToEdit      The path to the INI file to be modified or created.
     * @param desiredSection  The name of the section in which the key-value pair should be added or updated.
     * @param desiredKey      The key for the key-value pair to be added or updated.
     * @param desiredValue    The new value for the key-value pair.
     */
    void setIniFileValue(const std::string& fileToEdit, const std::string& desiredSection, const std::string& desiredKey, const std::string& desiredValue, const std::string& comment) {
        setIniFile(fileToEdit, desiredSection, desiredKey, desiredValue, "", comment);
    }
    
    /**
     * @brief Sets the key name to a new name in an INI file within the specified section and cleans the formatting.
     *
     * This function sets the key name to a new name within the given section of the INI file.
     * If the key or section does not exist, it creates them. After updating the INI file,
     * it cleans the formatting to ensure proper INI file structure.
     *
     * @param fileToEdit      The path to the INI file to be modified or created.
     * @param desiredSection  The name of the section in which the key-name change should occur.
     * @param desiredKey      The key name to be changed.
     * @param desiredNewKey   The new key name to replace the original key name.
     */
    void setIniFileKey(const std::string& fileToEdit, const std::string& desiredSection, const std::string& desiredKey, const std::string& desiredNewKey, const std::string& comment) {
        setIniFile(fileToEdit, desiredSection, desiredKey, "", desiredNewKey, comment);
    }
    
    
        
    /**
     * @brief Adds a new section to an INI file.
     *
     * This function adds a new section with the specified name to the INI file located at the
     * specified path. If the section already exists, it does nothing.
     *
     * @param filePath The path to the INI file.
     * @param sectionName The name of the section to add.
     */
    void addIniSection(const std::string& filePath, const std::string& sectionName) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        FILE* inputFile = fopen(filePath.c_str(), "r");
        if (!inputFile) {
            // Create new file with just the section if file doesn't exist
            FILE* newFile = fopen(filePath.c_str(), "w");
            if (newFile) {
                fputSection(newFile, sectionName);
                fclose(newFile);
            }
            #if USING_LOGGING_DIRECTIVE
            else {
                if (!disableLogging)
                    logMessage("Error: Failed to create new INI file.");
            }
            #endif
            return;
        }
    
        const std::string tempPath = filePath + ".tmp";
        FILE* tempFile = fopen(tempPath.c_str(), "w");
        if (!tempFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Error: Failed to create a temporary file.");
            #endif
            fclose(inputFile);
            return;
        }
    
        // Pre-calculate section comparison values
        const size_t sectionNameLen = sectionName.length();
        const size_t fullSectionLen = sectionNameLen + 2; // [ + sectionName + ]
        
        // Declare all variables outside the loop
        auto linePtr = std::make_unique<char[]>(1024);
        char* line = linePtr.get();
        bool sectionExists = false;
        size_t len = 0;
        const char* end;
        
        size_t content_len;

        // First pass: check if section exists and copy all content
        while (fgets(line, 1024, inputFile)) {
            len = strlen(line);
            
            // Optimize section detection without string copying
            if (len >= fullSectionLen && line[0] == '[') {
                // Find end of line content (excluding newlines)
                end = line + len - 1;
                while (end > line && (*end == '\n' || *end == '\r')) --end;
                
                // Check if this could be our section
                if (end > line && *end == ']') {
                    content_len = end - line + 1;
                    if (content_len == fullSectionLen) {
                        // Direct memory comparison - much faster than string creation
                        if (memcmp(line + 1, sectionName.c_str(), sectionNameLen) == 0) {
                            sectionExists = true;
                            // Early optimization: write remaining file and exit loop
                            fputs(line, tempFile);
                            
                            // Copy rest of file efficiently
                            while (fgets(line, sizeof(line), inputFile)) {
                                fputs(line, tempFile);
                            }
                            break;
                        }
                    }
                }
            }
            
            // Always write the line as-is
            fputs(line, tempFile);
        }
    
        // If the section does not exist, add it at the end
        if (!sectionExists) {
            // Check if we need a newline before the new section
            if (ftell(tempFile) > 0) {
                fseek(tempFile, -1, SEEK_END);
                char lastChar;
                if (fread(&lastChar, 1, 1, tempFile) == 1 && lastChar != '\n') {
                    fseek(tempFile, 0, SEEK_END);
                    fputc('\n', tempFile);
                } else {
                    fseek(tempFile, 0, SEEK_END);
                }
            }
            
            fputSection(tempFile, sectionName);
        }
    
        fclose(inputFile);
        fclose(tempFile);
        
        // Replace the original file with the temp file
        if (std::remove(filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to delete the original file: " + filePath);
            #endif
            // Clean up temp file on error
            std::remove(tempPath.c_str());
            return;
        }
    
        if (std::rename(tempPath.c_str(), filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to rename the temporary file: " + tempPath);
            #endif
        }
    }
    
    
    /**
     * @brief Renames a section in an INI file.
     *
     * This function renames the section with the specified current name to the specified new name
     * in the INI file located at the specified path. If the current section does not exist, or if the
     * new section name already exists, it does nothing.
     *
     * @param filePath The path to the INI file.
     * @param currentSectionName The name of the section to rename.
     * @param newSectionName The new name for the section.
     */
    void renameIniSection(const std::string& filePath, const std::string& currentSectionName, const std::string& newSectionName) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        FILE* configFile = fopen(filePath.c_str(), "r");
        if (!configFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to open the input file: " + filePath);
            #endif
            return;
        }
    
        const std::string tempPath = filePath + ".tmp";
        FILE* tempFile = fopen(tempPath.c_str(), "w");
        if (!tempFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to create the temporary file: " + tempPath);
            #endif
            fclose(configFile);
            return;
        }
        
        auto linePtr = std::make_unique<char[]>(1024);
        char* line = linePtr.get();
        std::string sectionName;
        std::string lineStr;

        while (fgets(line, 1024, configFile)) {
            lineStr = line;
            trim(lineStr); // Modifying lineStr directly
            sectionName.clear();
    
            if (!lineStr.empty() && lineStr[0] == '[' && lineStr[lineStr.length() - 2] == ']') {
                sectionName = lineStr.substr(1, lineStr.length() - 2);
                fputSection(tempFile, sectionName == currentSectionName ? newSectionName.c_str() : sectionName.c_str());
            } else {
                fputLine(tempFile, line);
            }
        }
    
        fclose(configFile);
        fclose(tempFile);
    
        // Replace the original file with the modified temporary file
        if (remove(filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to delete the original file: " + filePath);
            #endif
            return;
        }
    
        if (rename(tempPath.c_str(), filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to rename the temporary file: " + tempPath);
            #endif
        }
    }

    
    /**
     * @brief Removes a section from an INI file.
     *
     * This function removes the section with the specified name, including all its associated key-value
     * pairs, from the INI file located at the specified path. If the section does not exist in the file,
     * it does nothing.
     *
     * @param filePath The path to the INI file.
     * @param sectionName The name of the section to remove.
     */
    void removeIniSection(const std::string& filePath, const std::string& sectionName) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        FILE* configFile = fopen(filePath.c_str(), "r");
        if (!configFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to open the input file: " + filePath);
            #endif
            return;
        }
    
        std::string tempPath = filePath + ".tmp";
        FILE* tempFile = fopen(tempPath.c_str(), "w");
        if (!tempFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to create the temporary file: " + tempPath);
            #endif
            fclose(configFile);
            return;
        }
    
        // Pre-calculate section comparison values
        const size_t sectionNameLen = sectionName.length();
        const size_t fullSectionLen = sectionNameLen + 2; // [ + sectionName + ]
    
        auto linePtr = std::make_unique<char[]>(1024);
        char* line = linePtr.get();
        std::string currentSection;
        bool inSectionToRemove = false;
        
        size_t len;
        const char* start;
        const char* end;
        
        size_t trimmed_len;
        while (fgets(line, 1024, configFile)) {
            len = strlen(line);
            
            // Early exit for empty lines
            if (len == 0) {
                if (!inSectionToRemove) {
                    fputs(line, tempFile);
                }
                continue;
            }
            
            // Manual trim for better performance - find start of non-whitespace
            start = line;
            while (*start == ' ' || *start == '\t') ++start;
            
            // Find end of non-whitespace (working backwards from known end)
            end = line + len - 1;
            while (end >= start && (*end == '\n' || *end == '\r' || *end == ' ' || *end == '\t')) --end;
            
            // Early exit for whitespace-only lines
            if (end < start) {
                if (!inSectionToRemove) {
                    fputs(line, tempFile);
                }
                continue;
            }
            
            // Calculate trimmed length
            trimmed_len = end - start + 1;
            
            // Check if this is a section header
            if (trimmed_len >= 3 && *start == '[' && *end == ']') {
                // Optimize section detection with direct comparison
                if (trimmed_len == fullSectionLen) {
                    // Direct memory comparison - much faster than string creation
                    if (memcmp(start + 1, sectionName.c_str(), sectionNameLen) == 0) {
                        inSectionToRemove = true;
                        continue; // Skip writing this section header
                    }
                }
                
                // Different section - not the one to remove
                inSectionToRemove = false;
                fputs(line, tempFile);
            } else if (!inSectionToRemove) {
                // Write the line as-is to preserve formatting
                fputs(line, tempFile);
            }
            // If inSectionToRemove is true, skip writing this line
        }
    
        fclose(configFile);
        fclose(tempFile);
    
        // Replace the original file with the temp file
        if (remove(filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to delete the original file: " + filePath);
            #endif
            return;
        }
    
        if (rename(tempPath.c_str(), filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to rename the temporary file: " + tempPath);
            #endif
        }
    }
    

    /**
     * @brief Removes a key-value pair from an INI file.
     */
    void removeIniKey(const std::string& filePath, const std::string& sectionName, const std::string& keyName) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        FILE* configFile = fopen(filePath.c_str(), "r");
        if (!configFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to open the input file: " + filePath);
            #endif
            return;
        }
    
        std::string tempPath = filePath + ".tmp";
        FILE* tempFile = fopen(tempPath.c_str(), "w");
        if (!tempFile) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to create the temporary file: " + tempPath);
            #endif
            fclose(configFile);
            return;
        }
    
        // Declare all variables outside the loop for efficiency
        auto linePtr = std::make_unique<char[]>(1024);
        char* line = linePtr.get();
        std::string currentSection;
        std::string lineStr;
        std::string trimmedLine;
        std::string lineKey;
        
        bool inTargetSection = false;
        size_t eqPos;
        
        while (fgets(line, 1024, configFile)) {
            lineStr.assign(line);
            
            // Create a trimmed copy for parsing
            trimmedLine = lineStr;
            if (!trimmedLine.empty() && trimmedLine.back() == '\n') {
                trimmedLine.pop_back();
                if (!trimmedLine.empty() && trimmedLine.back() == '\r') {
                    trimmedLine.pop_back();
                }
            }
            trim(trimmedLine);
    
            if (!trimmedLine.empty() && trimmedLine.front() == '[' && trimmedLine.back() == ']') {
                currentSection.assign(trimmedLine, 1, trimmedLine.length() - 2);
                inTargetSection = (currentSection == sectionName);
                fputs(line, tempFile); // Write original line
            } else if (inTargetSection) {
                // Check if line starts with the key (handle spaces around =)
                eqPos = trimmedLine.find('=');
                if (eqPos != std::string::npos) {
                    lineKey.assign(trimmedLine, 0, eqPos);
                    trim(lineKey);
                    if (lineKey == keyName) {
                        continue; // Skip this line
                    }
                }
                fputs(line, tempFile);
            } else {
                fputs(line, tempFile);
            }
        }
    
        fclose(configFile);
        fclose(tempFile);

        // Replace the original file with the temp file
        if (remove(filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to delete the original file: " + filePath);
            #endif
            return;
        }
    
        if (rename(tempPath.c_str(), filePath.c_str()) != 0) {
            #if USING_LOGGING_DIRECTIVE
            if (!disableLogging)
                logMessage("Failed to rename the temporary file: " + tempPath);
            #endif
        }
    }
    
    
    bool syncIniValue(std::map<std::string, std::map<std::string, std::string>>& packageConfigData,
                       const std::string& packageConfigIniPath,
                       const std::string& optionName,
                       const std::string& key,
                       std::string& value) {
        auto optionIt = packageConfigData.find(optionName);
        
        // Check if option exists and has the key
        if (optionIt != packageConfigData.end()) {
            auto it = optionIt->second.find(key);
            if (it != optionIt->second.end()) {
                value = it->second;  // Load existing value from config
                return false;  // Value exists, we're done
            }
        }
        
        // Key/section doesn't exist - add it (will be saved later in batch)
        packageConfigData[optionName][key] = value;
        return true;
    }
    
    
    /**
     * @brief Parses a command line into individual parts, handling quoted strings.
     *
     * @param line The command line to parse.
     * @return A vector of strings containing the parsed command parts.
     */
    std::vector<std::string> parseCommandLine(const std::string& line) {
        std::vector<std::string> commandParts;
        
        const char* const data = line.data();
        const char* const end = data + line.length();
        const char* pos = data;
        
        while (pos < end) {
            // Skip leading whitespace
            while (pos < end && (*pos == ' ' || *pos == '\t')) {
                ++pos;
            }
            
            if (pos >= end) break;
            
            const char* argStart = pos;
            const char* argEnd = pos;
            
            if (*pos == '\'' || *pos == '"') {
                // Quoted argument
                const char quoteChar = *pos;
                ++pos; // Skip opening quote
                argStart = pos;
                
                // Find closing quote
                while (pos < end && *pos != quoteChar) {
                    ++pos;
                }
                
                argEnd = pos;
                if (pos < end) ++pos; // Skip closing quote

                // Always push quoted tokens, even empty ones ('' or "" are valid
                // empty labels used in table rows to produce a blank left column).
                commandParts.emplace_back(argStart, argEnd - argStart);
            } else {
                // Unquoted argument
                while (pos < end && *pos != ' ' && *pos != '\t' && *pos != '\'' && *pos != '"') {
                    ++pos;
                }
                argEnd = pos;

                // Skip standalone "=" — it's the INI assignment separator (key = value),
                // never a meaningful command argument.
                if (argEnd > argStart && !(argEnd - argStart == 1 && *argStart == '=')) {
                    commandParts.emplace_back(argStart, argEnd - argStart);
                }
            }
        }
        
        return commandParts;
    }
        
    
    /**
     * @brief Loads and parses options from an INI file.
     *
     * This function reads and parses options from an INI file, organizing them by section.
     *
     * @param packageIniPath The path to the INI file.
     * @return A vector containing pairs of section names and their associated key-value pairs.
     */
    std::vector<std::pair<std::string, std::vector<std::vector<std::string>>>> loadOptionsFromIni(const std::string& packageIniPath) {
        auto fileMutex = getFileMutex(packageIniPath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);
        
        FILE* packageFile = fopen(packageIniPath.c_str(), "r");
        if (!packageFile) return {};
        
        std::vector<std::pair<std::string, std::vector<std::vector<std::string>>>> options;
        options.reserve(32); // Reserve reasonable capacity
        
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        std::string currentSection;
        std::vector<std::vector<std::string>> sectionCommands;
        sectionCommands.reserve(16);
    
        while (fgets(buffer, 1024, packageFile)) {
            size_t len = strlen(buffer);
            
            // Strip trailing newline/carriage return
            if (len > 0 && buffer[len-1] == '\n') {
                if (--len > 0 && buffer[len-1] == '\r') --len;
            }
            
            if (len == 0 || buffer[0] == '#') continue;
            
            // Section header
            if (buffer[0] == '[' && buffer[len-1] == ']') {
                if (!currentSection.empty()) {
                    options.emplace_back(std::move(currentSection), std::move(sectionCommands));
                    sectionCommands.clear();
                    sectionCommands.reserve(16);
                }
                currentSection.assign(buffer + 1, len - 2);
            } else if (!currentSection.empty()) {
                // Parse command directly from buffer - avoid string construction
                sectionCommands.push_back(parseCommandLine(std::string(buffer, len)));
            }
        }
    
        if (!currentSection.empty()) {
            options.emplace_back(std::move(currentSection), std::move(sectionCommands));
        }
        
        fclose(packageFile);

        return options;
    }

    /**
     * @brief Loads a specific section from an INI file.
     *
     * This function reads and parses a specific section from an INI file.
     *
     * @param packageIniPath The path to the INI file.
     * @param sectionName The name of the section to load.
     * @return A vector of commands within the specified section.
     */
    std::vector<std::vector<std::string>> loadSpecificSectionFromIni(const std::string& packageIniPath, const std::string& sectionName) {
        auto fileMutex = getFileMutex(packageIniPath);
        std::shared_lock<std::shared_mutex> lock(*fileMutex);
        
        FILE* packageFile = fopen(packageIniPath.c_str(), "r");
        if (!packageFile) return {};
        
        std::vector<std::vector<std::string>> sectionCommands;
        sectionCommands.reserve(16);
        
        auto bufferPtr = std::make_unique<char[]>(1024);
        char* buffer = bufferPtr.get();
        bool inTargetSection = false;
        
        while (fgets(buffer, 1024, packageFile)) {
            size_t len = strlen(buffer);
            
            // Strip trailing newline/carriage return
            if (len > 0 && buffer[len-1] == '\n') {
                if (--len > 0 && buffer[len-1] == '\r') --len;
            }
            
            if (len == 0 || buffer[0] == '#') continue;
            
            // Section header
            if (buffer[0] == '[' && buffer[len-1] == ']') {
                if (len > 2) {
                    size_t sectionLen = len - 2;
                    
                    // Direct comparison without constructing string
                    bool isTarget = (sectionLen == sectionName.length() && 
                                    std::memcmp(buffer + 1, sectionName.data(), sectionLen) == 0);
                    
                    // Early exit: found target section and now leaving it
                    if (inTargetSection && !isTarget) {
                        break;
                    }
                    
                    inTargetSection = isTarget;
                }
            } else if (inTargetSection) {
                sectionCommands.push_back(parseCommandLine(std::string(buffer, len)));
            }
        }
    
        fclose(packageFile);
    
        return sectionCommands;
    }
    

    /**
     * @brief Saves INI data structure to a file.
     *
     * This function writes a complete INI data structure to the specified file path.
     * The data structure should be organized as sections containing key-value pairs.
     *
     * @param filePath The path to the INI file to write.
     * @param data The complete INI data structure to save.
     */
    void saveIniFileData(const std::string& filePath, const std::map<std::string, std::map<std::string, std::string>>& data) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;

        // Build the whole file first: "[section]\n", then "key=value\n" lines, and a blank
        // line after each section.
        std::string content;
        content.reserve(4096);
        for (const auto& section : data) {
            content += '[';
            content += section.first;
            content += "]\n";
            for (const auto& kv : section.second) {
                content += kv.first;
                content += '=';
                content += kv.second;
                content += '\n';
            }
            content += '\n'; // Section separator
        }

        writeIniContent(filePath, content);
    }



    enum class KeyOp { ADD, REMOVE };
    
    /**
     * @brief Internal helper for pattern-based key operations.
     * Section-buffered approach for clean formatting with minimal code size.
     */
    void processKeysInMatchingSections(const std::string& filePath, const std::string& patternKey,
                                       const std::string& targetKey, const std::string& value,
                                       KeyOp operation) {
        auto fileMutex = getFileMutex(filePath);
        std::unique_lock<std::shared_mutex> lock(*fileMutex);
        IniWriteMark writeMark;
        
        const std::string tempPath = filePath + ".tmp";
        const bool matchAll = patternKey.empty();
        
        FILE* in = fopen(filePath.c_str(), "r");
        if (!in) return;
        FILE* out = fopen(tempPath.c_str(), "w");
        if (!out) { fclose(in); return; }
        
        char buf[1024];
        std::vector<std::string> section;
        bool inMatch = matchAll;
        size_t patIdx = SIZE_MAX, tgtIdx = SIZE_MAX;
        size_t len;
        
        while (fgets(buf, sizeof(buf), in)) {
            len = strlen(buf);
            if (len > 0 && buf[len-1] == '\n') buf[--len] = '\0';
            if (len > 0 && buf[len-1] == '\r') buf[--len] = '\0';
            
            std::string line(buf), tl = line;
            trim(tl);
            
            if (!tl.empty() && tl[0] == '[' && tl.back() == ']') {
                // Flush previous section
                if (!section.empty() && inMatch) {
                    if (operation == KeyOp::ADD) {
                        // If target exists, update it in place; otherwise insert after pattern
                        size_t insertAt = (tgtIdx != SIZE_MAX) ? SIZE_MAX : (matchAll ? section.size() : patIdx + 1);
                        for (size_t i = 0; i < section.size(); ++i) {
                            if (i == tgtIdx) {
                                fputKeyValue(out, targetKey, value);
                            } else {
                                fputLine(out, section[i]);
                            }
                            if (i + 1 == insertAt) {
                                fputKeyValue(out, targetKey, value);
                            }
                        }
                    } else if (operation == KeyOp::REMOVE) {
                        for (size_t i = 0; i < section.size(); ++i) {
                            if (i != tgtIdx) fputLine(out, section[i]);
                        }
                    }
                } else {
                    for (const auto& l : section) fputLine(out, l);
                }
                
                section.clear();
                fputLine(out, buf);
                inMatch = matchAll;
                patIdx = tgtIdx = SIZE_MAX;
                continue;
            }
            
            size_t eq = tl.find('=');
            if (eq != std::string::npos) {
                std::string k(tl, 0, eq);
                trim(k);
                if (!matchAll && k == patternKey) { inMatch = true; patIdx = section.size(); }
                if (k == targetKey) tgtIdx = section.size();
            }
            
            section.push_back(buf);
        }
        
        // Flush last section
        if (!section.empty() && inMatch) {
            if (operation == KeyOp::ADD) {
                size_t insertAt = (tgtIdx != SIZE_MAX) ? SIZE_MAX : (matchAll ? section.size() : patIdx + 1);
                for (size_t i = 0; i < section.size(); ++i) {
                    if (i == tgtIdx) {
                        fputKeyValue(out, targetKey, value);
                    } else {
                        fputLine(out, section[i]);
                    }
                    if (i + 1 == insertAt) {
                        fputKeyValue(out, targetKey, value);
                    }
                }
            } else if (operation == KeyOp::REMOVE) {
                for (size_t i = 0; i < section.size(); ++i) {
                    if (i != tgtIdx) fputLine(out, section[i]);
                }
            }
        } else {
            for (const auto& l : section) fputLine(out, l);
        }
        
        fclose(in);
        fclose(out);
        
        std::remove(filePath.c_str());
        std::rename(tempPath.c_str(), filePath.c_str());
    }


    /**
     * @brief Adds a key-value pair to all sections that contain a specified pattern key.
     *
     * If patternKey is empty, the key-value pair will be added to ALL sections.
     * If patternKey is specified, only sections containing that key will be modified.
     *
     * @param filePath The path to the INI file.
     * @param patternKey The key to search for (empty = all sections).
     * @param newKey The new key to add.
     * @param newValue The value for the new key.
     */
    void addKeyToMatchingSections(const std::string& filePath, const std::string& patternKey, 
                                   const std::string& newKey, const std::string& newValue) {
        processKeysInMatchingSections(filePath, patternKey, newKey, newValue, KeyOp::ADD);
    }

    
    /**
     * @brief Removes a key from all sections that contain a specified pattern key.
     *
     * If patternKey is empty, the key will be removed from ALL sections.
     * If patternKey is specified, only sections containing that key will have keyToRemove deleted.
     *
     * @param filePath The path to the INI file.
     * @param patternKey The key to search for (empty = all sections).
     * @param keyToRemove The key to remove from matching sections.
     */
    void removeKeyFromMatchingSections(const std::string& filePath, const std::string& patternKey, 
                                        const std::string& keyToRemove) {
        processKeysInMatchingSections(filePath, patternKey, keyToRemove, "", KeyOp::REMOVE);
    }


}