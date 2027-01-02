/********************************************************************************
 * Custom Fork Information
 * 
 * File: tesla.cpp
 * Author: ppkantorski
 * Description: 
 *   This file serves as the core logic for the Ultrahand Overlay project's custom fork
 *   of libtesla, an overlay executor. Within this file, you will find a collection of
 *   functions, menu structures, and interaction logic designed to facilitate the
 *   smooth execution and flexible customization of overlays within the project.
 *
 *   For the latest updates and contributions, visit the project's GitHub repository.
 *   (GitHub Repository: https://github.com/ppkantorski/Ultrahand-Overlay)
 *
 *   Note: Please be aware that this notice cannot be altered or removed. It is a part
 *   of the project's documentation and must remain intact.
 *
 *  Copyright (c) 2023-2027 ppkantorski
 ********************************************************************************/


#include <tesla.hpp>

// ---------------------------------------------------------------------------
// usingLNY2 — defined here, not in the header.
// 69-line file I/O + malloc body: inlining it into every TU would bloat every
// object file that includes tesla.hpp. Called from exactly one place.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// detectLNY2FromBuffers — the shared core of all MOD0/LNY2 checks.
// Both usingLNY2() and getOverlayInfo() (utils.hpp) call this so the
// detection logic lives in exactly one place.
// ---------------------------------------------------------------------------
bool detectLNY2FromBuffers(const uint8_t* frontBuf, size_t frontReadSize,
                           uint32_t text_offset, uint32_t mod0_rel,
                           size_t fileSz, FILE* file)
{
    if (text_offset >= fileSz || mod0_rel == 0 || text_offset > fileSz - mod0_rel)
        return false;

    const uint32_t mod0_offset = text_offset + mod0_rel;

    // MOD0 is within the already-loaded front buffer
    if (mod0_offset < frontReadSize && mod0_offset <= frontReadSize - 60) {
        const uint8_t* p = frontBuf + mod0_offset;
        if (memcmp(p, "MOD0", 4) == 0 && memcmp(p + 52, "LNY2", 4) == 0)
            return *reinterpret_cast<const uint32_t*>(p + 56) >= 1;
    }
    // MOD0 lies beyond the front buffer — do a targeted read
    else if (mod0_offset < fileSz && mod0_offset <= fileSz - 60) {
        uint8_t mod0Buf[60];
        fseek(file, mod0_offset, SEEK_SET);
        if (fread(mod0Buf, 1, 60, file) == 60) {
            if (memcmp(mod0Buf, "MOD0", 4) == 0 && memcmp(mod0Buf + 52, "LNY2", 4) == 0)
                return *reinterpret_cast<const uint32_t*>(mod0Buf + 56) >= 1;
        }
    }
    return false;
}

bool usingLNY2(const std::string& filePath) {
    FILE* file = fopen(filePath.c_str(), "rb");
    if (!file)
        return false;

    fseek(file, 0, SEEK_END);
    const long fileSize = ftell(file);
    if (fileSize < (long)(sizeof(NroStart) + sizeof(NroHeader))) {
        fclose(file);
        return false;
    }
    const size_t fileSz = (size_t)fileSize;
    fseek(file, 0, SEEK_SET);

    constexpr size_t FRONT_READ_SIZE = 8192;
    const size_t frontReadSize = (fileSz < FRONT_READ_SIZE) ? fileSz : FRONT_READ_SIZE;
    uint8_t* frontBuf = (uint8_t*)malloc(frontReadSize);
    if (!frontBuf) { fclose(file); return false; }

    if (fread(frontBuf, 1, frontReadSize, file) != frontReadSize) {
        free(frontBuf); fclose(file); return false;
    }

    const uint32_t mod0_rel    = *reinterpret_cast<const uint32_t*>(frontBuf + 0x4);
    const uint32_t text_offset = *reinterpret_cast<const uint32_t*>(frontBuf + 0x20);

    const bool result = detectLNY2FromBuffers(frontBuf, frontReadSize,
                                              text_offset, mod0_rel, fileSz, file);
    free(frontBuf);
    fclose(file);
    return result;
}

// ---------------------------------------------------------------------------
// usingULTR2 — checks for the Switch 2 signature (last 5 bytes are "ULTR2").
// ---------------------------------------------------------------------------
bool usingULTR2(const std::string& filePath) {
    FILE* file = fopen(filePath.c_str(), "rb");
    if (!file)
        return false;
    char tail[5];
    const bool result = fseek(file, -5, SEEK_END) == 0 &&
                        fread(tail, 1, sizeof(tail), file) == sizeof(tail) &&
                        memcmp(tail, "ULTR2", 5) == 0;
    fclose(file);
    return result;
}

namespace tsl {

// ---------------------------------------------------------------------------
// Theme color variables
// ---------------------------------------------------------------------------

Color logoColor1;
Color logoColor2;

size_t defaultBackgroundAlpha = 0;
Color defaultBackgroundColor;
Color defaultTextColor;
Color notificationBorderColor;
Color notificationTextColor;
Color notificationTitleColor;
Color notificationTimeColor;
Color headerTextColor;
Color headerSeparatorColor;
Color starColor;
Color selectionStarColor;
Color buttonColor;
Color bottomTextColor;
Color bottomSeparatorColor;
Color unfocusedColor;
Color topSeparatorColor;

Color defaultOverlayColor;
Color defaultPackageColor;
Color defaultScriptColor;
Color clockColor;
Color temperatureColor;
Color batteryColor;
Color batteryChargingColor;
Color batteryLowColor;
size_t widgetBackdropAlpha = 0;
Color widgetBackdropColor;
Color widgetBorderColor;

Color overlayTextColor;
Color ultOverlayTextColor;
Color packageTextColor;
Color ultPackageTextColor;

Color bannerVersionTextColor;
Color overlayVersionTextColor;
Color ultOverlayVersionTextColor;
Color packageVersionTextColor;
Color ultPackageVersionTextColor;
Color onTextColor;
Color offTextColor;

//#if IS_LAUNCHER_DIRECTIVE
Color dynamicLogoRGB1;
Color dynamicLogoRGB2;
//#endif

bool   invertBGClickColor = false;

size_t selectionBGAlpha = 0;
Color  selectionBGColor;

Color highlightColor1;
Color highlightColor2;
Color highlightColor3;
Color highlightColor4;

// Has a meaningful default — initialized to ColorHighlight
Color s_highlightColor = tsl::style::color::ColorHighlight;

size_t clickAlpha = 0;
Color  clickColor;

size_t progressAlpha = 0;
Color  progressColor;

Color scrollBarColor;
Color scrollBarWallColor;

size_t separatorAlpha = 0;
Color  separatorColor;

// Constant — initialized once here via RGB888()
const Color edgeSeparatorColor = RGB888("303030");

Color textSeparatorColor;

Color selectedTextColor;
Color selectedValueTextColor;
Color inprogressTextColor;
Color invalidTextColor;
Color clickTextColor;

Color  tableBorderColor;
size_t tableBGAlpha = 0;
Color  tableBGColor;
Color  sectionTextColor;
Color  infoTextColor;
Color  warningTextColor;

Color healthyRamTextColor;
Color neutralRamTextColor;
Color badRamTextColor;

Color trackBarSliderColor;
Color trackBarSliderBorderColor;
Color trackBarSliderMalleableColor;
Color trackBarFullColor;
Color trackBarEmptyColor;

// Switch 2 style colours -- formerly hard-coded RGBA4444 literals, now theme-driven.
Color s2HighlightColor1;
Color s2HighlightColor2;
Color s2HighlightColor3;
Color s2HighlightColor3Deep;
Color s2HighlightColor4;
Color s2HighlightColor4Deep;

Color s2AltHighlightColor1;
Color s2AltHighlightColor2;
Color s2AltHighlightColor3;
Color s2AltHighlightColor3Deep;
Color s2AltHighlightColor4;
Color s2AltHighlightColor4Deep;

Color s2TableBorderColor1;
Color s2TableBorderColor2;
Color s2TableBorderColor3;
Color s2TableBorderColor3Deep;
Color s2TableBorderColor4;
Color s2TableBorderColor4Deep;

Color s2WidgetBorderColor1;
Color s2WidgetBorderColor2;
Color s2WidgetBorderColor3;
Color s2WidgetBorderColor3Deep;
Color s2WidgetBorderColor4;
Color s2WidgetBorderColor4Deep;

Color s2RadioRingColor;
Color s2RadioSelectedColor;
Color s2RadioInprogressColor;
Color s2RadioInnerColor;

Color s2ToggleOnColor;
Color s2ToggleOffColor;
Color s2ToggleCircleColor;
Color s2ToggleLockedCircleColor;


// Prepare a map of default settings
constexpr ThemeDefault defaultThemeSettings[] = {
    // Must stay sorted alphabetically for binary search
    {"bad_ram_text_color",              "FF0000"},
    {"banner_version_text_color",       "AAAAAA"},
    {"battery_charging_color",          "00FF00"},
    {"battery_color",                   "FFFF45"},
    {"battery_low_color",               "FF0000"},
    {"bg_alpha",                        "13"},
    {"bg_color",                        "000000"},
    {"bottom_button_color",             "FFFFFF"},
    {"bottom_separator_color",          "FFFFFF"},
    {"bottom_text_color",               "FFFFFF"},
    {"unfocused_color",                 "666666"},
    {"click_alpha",                     "7"},
    {"click_color",                     "7777CC"},
    {"click_text_color",                "FFFFFF"},
    {"clock_color",                     "FFFFFF"},
    {"default_overlay_color",           "FFFFFF"},
    {"default_package_color",           "FFFFFF"},
    {"default_script_color",            "FF33FF"},
    {"dynamic_logo_color_1",            "EEEE77"},
    {"dynamic_logo_color_2",            "EE7777"},
    {"header_separator_color",          "FFFFFF"},
    {"header_text_color",               "FFFFFF"},
    {"healthy_ram_text_color",          "00FF00"},
    {"highlight_color_1",               "2288CC"},
    {"highlight_color_2",               "88FFFF"},
    {"highlight_color_3",               "FFFF45"},
    {"highlight_color_4",               "F7253E"},
    {"inprogress_text_color",           "FFFF45"},
    {"invalid_text_color",              "FF0000"},
    {"invert_bg_click_color",           "false"},
    {"logo_color_1",                    "FFFFFF"},
    {"logo_color_2",                    "8888CC"},
    {"neutral_ram_text_color",          "FFAA00"},
    {"notification_border_color",       "555555"},
    {"notification_text_color",         "FFFFFF"},
    {"notification_title_color",        "FFFFFF"},
    {"notification_time_color",         "AAAAAA"},
    {"off_text_color",                  "AAAAAA"},
    {"on_text_color",                   "00FFDD"},
    {"overlay_text_color",              "FFFFFF"},
    {"overlay_version_text_color",      "AAAAAA"},
    {"package_text_color",              "FFFFFF"},
    {"package_version_text_color",      "AAAAAA"},
    {"progress_alpha",                  "7"},
    {"progress_color",                  "253EF7"},
    {"s2_alt_highlight_color_1",        "FFAA11"},
    {"s2_alt_highlight_color_2",        "FFFF00"},
    {"s2_alt_highlight_color_3",        "FF0088"},
    {"s2_alt_highlight_color_3_deep",   "FF1100"},
    {"s2_alt_highlight_color_4",        "FF22DD"},
    {"s2_alt_highlight_color_4_deep",   "FF3322"},
    {"s2_highlight_color_1",            "0066FF"},
    {"s2_highlight_color_2",            "8877FF"},
    {"s2_highlight_color_3",            "EEFFFF"},
    {"s2_highlight_color_3_deep",       "AAEEFF"},
    {"s2_highlight_color_4",            "FFDDDD"},
    {"s2_highlight_color_4_deep",       "FFBBBB"},
    {"s2_radio_inner_color",            "FFFFFF"},
    {"s2_radio_inprogress_color",       "9933EE"},
    {"s2_radio_ring_color",             "666666"},
    {"s2_radio_selected_color",         "0066EE"},
    {"s2_table_border_color_1",         "7755FF"},
    {"s2_table_border_color_2",         "6644FF"},
    {"s2_table_border_color_3",         "779999"},
    {"s2_table_border_color_3_deep",    "665577"},
    {"s2_table_border_color_4",         "AA9988"},
    {"s2_table_border_color_4_deep",    "775555"},
    {"s2_toggle_circle_color",          "FFFFFF"},
    {"s2_toggle_locked_circle_color",   "888888"},
    {"s2_toggle_off_color",             "555555"},
    {"s2_toggle_on_color",              "0066EE"},
    {"s2_widget_border_color_1",        "7755FF"},
    {"s2_widget_border_color_2",        "FCFC6E"},
    {"s2_widget_border_color_3",        "5AF291"},
    {"s2_widget_border_color_3_deep",   "5A91F2"},
    {"s2_widget_border_color_4",        "F2B7ED"},
    {"s2_widget_border_color_4_deep",   "F2915A"},
    {"scrollbar_color",                 "555555"},
    {"scrollbar_wall_color",            "AAAAAA"},
    {"selection_bg_alpha",              "11"},
    {"selection_bg_color",              "000000"},
    {"selection_star_color",            "FFFFFF"},
    {"selection_text_color",            "9ED0FF"},
    {"selection_value_text_color",      "FF7777"},
    {"separator_alpha",                 "15"},
    {"separator_color",                 "404040"},
    {"star_color",                      "FFFFFF"},
    {"table_bg_alpha",                  "12"},
    {"table_bg_color",                  "000000"},
    {"table_border_color",              "555555"},
    {"table_info_text_color",           "9ED0FF"},
    {"table_section_text_color",        "FFFFFF"},
    {"temperature_color",               "FFFFFF"},
    {"text_color",                      "FFFFFF"},
    {"text_separator_color",            "404040"},
    {"top_separator_color",             "404040"},
    {"trackbar_empty_color",            "404040"},
    {"trackbar_full_color",             "00FFDD"},
    {"trackbar_slider_border_color",    "505050"},
    {"trackbar_slider_color",           "606060"},
    {"trackbar_slider_malleable_color", "A0A0A0"},
    {"ult_overlay_text_color",          "9ED0FF"},
    {"ult_overlay_version_text_color",  "00FFDD"},
    {"ult_package_text_color",          "9ED0FF"},
    {"ult_package_version_text_color",  "00FFDD"},
    {"warning_text_color",              "FF7777"},
    {"widget_backdrop_alpha",           "12"},
    {"widget_backdrop_color",           "000000"},
    {"widget_border_color",             "8888CC"}
};
const size_t defaultThemeSettingsCount = sizeof(defaultThemeSettings) / sizeof(defaultThemeSettings[0]);

const char* getThemeDefault(const char* key) {
    size_t lo = 0, hi = defaultThemeSettingsCount;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        const int cmp = strcmp(defaultThemeSettings[mid].key, key);
        if (cmp == 0) return defaultThemeSettings[mid].value;
        if (cmp < 0)  lo = mid + 1;
        else          hi = mid;
    }
    return "";
}


bool isValidHexColor(std::string_view s) {
    if (s.size() != 6 && s.size() != 3) return false;
    for (char c : s) if (!isxdigit(c)) return false;
    return true;
}

bool getNamedColor(std::string_view name, Color& color) {
    static constexpr struct { const char* name; u16 rgba; } kColors[] = {
        {"green",  0xF0F0}, {"red",  0xF42F}, {"blue",   0xFF77}, {"yellow", 0xF0FF},
        {"orange", 0xF0AF}, {"pink", 0xFB6F}, {"purple", 0xF808}, {"white",  0xFFFF},
    };
    static const struct { const char* name; const Color* color; } kThemeColors[] = {
        {"text",        &defaultTextColor},    {"info",        &infoTextColor},
        {"header",      &headerTextColor},     {"warning",     &warningTextColor},
        {"section",     &sectionTextColor},    {"on_value",    &onTextColor},
        {"off_value",   &offTextColor},        {"healthy_ram", &healthyRamTextColor},
        {"neutral_ram", &neutralRamTextColor}, {"bad_ram",     &badRamTextColor},
    };
    for (const auto& c : kColors)      if (name == c.name) { color = Color(c.rgba); return true; }
    for (const auto& c : kThemeColors) if (name == c.name) { color = *c.color;      return true; }
    return false;
}


size_t readTextTag(const char* s, TextStyle& style) {
    if (s[0] != '{') return 0;
    if (s[1] == '/' && s[2] == '}') { style = TextStyle{}; return 3; }
    if (s[1] != '#' && s[1] != '$') return 0;
    const std::string_view name(s + 2, strcspn(s + 2, "{}"));
    if (s[2 + name.size()] != '}') return 0;
    Color color;
    if (s[1] == '$') {
        if (name == "bold")        style.bold   = true;
        else if (name == "italic") style.italic = true;
        else return 0;
    } else if (isValidHexColor(name)) {
        style.rgba = name.size() == 3 ? px8::expand(RGB888(std::string(name)).rgba)
                                      : __builtin_bswap32(static_cast<u32>(strtoul(s + 2, nullptr, 16)) << 8 | 0xFFu);
    } else if (getNamedColor(name, color)) {
        style.rgba = px8::expand(color.rgba) | 0xFF000000u;
    } else {
        return 0;
    }
    return name.size() + 3;
}

// Calls run(start, length, style) for each part of a text between its tags
template <typename Run>
static void forEachTextRun(const std::string& text, Run&& run) {
    TextStyle style;
    bool tagged = false;
    const char* start = text.c_str();
    const char* p = start;
    while (*p) {
        TextStyle next = style;
        const size_t len = (*p == '{') ? readTextTag(p, next) : 0;
        if (!len || (p[1] == '/' && !tagged)) { ++p; continue; }
        if (p != start) run(start, static_cast<size_t>(p - start), style);
        tagged = true;
        style  = next;
        start  = p += len;
    }
    if (p != start) run(start, static_cast<size_t>(p - start), style);
}

std::string stripTextTags(const std::string& text) {
    if (text.find('{') == std::string::npos) return text;
    std::string plain;
    plain.reserve(text.size());
    forEachTextRun(text, [&](const char* start, size_t len, const TextStyle&) { plain.append(start, len); });
    return plain;
}

void carryTextTags(const std::string& text, std::string* lines, size_t count) {
    if (text.find('{') == std::string::npos) return;
    const char* p = text.c_str();
    std::string on, passed, tagged;   // the tags that are on; those just passed; the line with its tags
    bool any = false;
    for (size_t i = 0; i < count; ++i) {
        tagged = on;
        for (const char c : lines[i]) {
            if (c != ' ') {
                // The text's next character, past tags, spaces and line breaks. Another one than c was
                // added by the wrapping ("-", "...", an indent): it keeps the style before it.
                const char* q = p;
                TextStyle style;
                bool anyNow = any;
                passed.clear();
                for (;;) {
                    const size_t len = readTextTag(q, style);
                    if (len && (q[1] != '/' || anyNow)) {
                        // (an end with nothing on would be text at a line's start)
                        if (q[1] != '/' || !on.empty() || !passed.empty()) passed.append(q, len);
                        q += len;
                        anyNow = true;
                    } else if (q[0] == '\\' && q[1] == 'n') q += 2;
                    else if (*q == ' ' || *q == '\n') ++q;
                    else break;
                }
                if (*q == c) {
                    p   = q + 1;
                    any = anyNow;
                    tagged += passed;
                    on     += passed;
                    if (const size_t end = on.rfind("{/}"); end != std::string::npos) on.erase(0, end + 3);
                }
            }
            tagged += c;
        }
        lines[i] = tagged;
    }
}

// ---------------------------------------------------------------------------
// initializeThemeVars
// Reads theme INI and populates all color vars above.
// Falls through to getThemeDefault() for any missing key so colors are always
// valid even when no theme file exists.
// ---------------------------------------------------------------------------
// Theme colours from already-parsed theme.ini data (parseOverlaySettings passes what
// initializeTheme just parsed and completed, instead of reading the same file again).
static void initializeThemeVarsFrom(const std::map<std::string, std::map<std::string, std::string>>& themeData);

void initializeThemeVars() {
    initializeThemeVarsFrom(ult::getParsedDataFromIniFile(ult::THEME_CONFIG_INI_PATH));
}

static void initializeThemeVarsFrom(const std::map<std::string, std::map<std::string, std::string>>& themeData) {

    auto getValue = [&](const char* key) -> const char* {
        auto sectionIt = themeData.find(ult::THEME_STR);
        if (sectionIt != themeData.end()) {
            auto it = sectionIt->second.find(key);
            if (it != sectionIt->second.end()) return it->second.c_str();
        }
        return getThemeDefault(key);
    };

    auto getColor = [&](const char* key, size_t alpha = 15) {
        return RGB888(getValue(key), alpha);
    };

    auto getAlpha = [&](const char* key) {
        return ult::stoi(getValue(key));
    };


    logoColor1      = getColor("logo_color_1");
    logoColor2      = getColor("logo_color_2");

    //#if IS_LAUNCHER_DIRECTIVE
    dynamicLogoRGB1 = getColor("dynamic_logo_color_1");
    dynamicLogoRGB2 = getColor("dynamic_logo_color_2");
    //#endif

    defaultBackgroundAlpha       = getAlpha("bg_alpha");
    defaultBackgroundColor       = getColor("bg_color", defaultBackgroundAlpha);
    defaultTextColor             = getColor("text_color");
    notificationBorderColor      = getColor("notification_border_color");
    notificationTextColor        = getColor("notification_text_color");
    notificationTitleColor       = getColor("notification_title_color");
    notificationTimeColor        = getColor("notification_time_color");
    headerTextColor              = getColor("header_text_color");
    headerSeparatorColor         = getColor("header_separator_color");
    starColor                    = getColor("star_color");
    selectionStarColor           = getColor("selection_star_color");
    buttonColor                  = getColor("bottom_button_color");
    bottomTextColor              = getColor("bottom_text_color");
    bottomSeparatorColor         = getColor("bottom_separator_color");
    unfocusedColor               = getColor("unfocused_color");
    topSeparatorColor            = getColor("top_separator_color");
    defaultOverlayColor          = getColor("default_overlay_color");
    defaultPackageColor          = getColor("default_package_color");
    defaultScriptColor           = getColor("default_script_color");
    clockColor                   = getColor("clock_color");
    temperatureColor             = getColor("temperature_color");
    batteryColor                 = getColor("battery_color");
    batteryChargingColor         = getColor("battery_charging_color");
    batteryLowColor              = getColor("battery_low_color");
    widgetBackdropAlpha          = getAlpha("widget_backdrop_alpha");
    widgetBackdropColor          = getColor("widget_backdrop_color", widgetBackdropAlpha);
    widgetBorderColor            = getColor("widget_border_color");
    overlayTextColor             = getColor("overlay_text_color");
    ultOverlayTextColor          = getColor("ult_overlay_text_color");
    packageTextColor             = getColor("package_text_color");
    ultPackageTextColor          = getColor("ult_package_text_color");
    bannerVersionTextColor       = getColor("banner_version_text_color");
    overlayVersionTextColor      = getColor("overlay_version_text_color");
    ultOverlayVersionTextColor   = getColor("ult_overlay_version_text_color");
    packageVersionTextColor      = getColor("package_version_text_color");
    ultPackageVersionTextColor   = getColor("ult_package_version_text_color");
    onTextColor                  = getColor("on_text_color");
    offTextColor                 = getColor("off_text_color");
    invertBGClickColor           = (getValue("invert_bg_click_color") == ult::TRUE_STR);
    selectionBGAlpha             = getAlpha("selection_bg_alpha");
    selectionBGColor             = getColor("selection_bg_color", selectionBGAlpha);
    highlightColor1              = getColor("highlight_color_1");
    highlightColor2              = getColor("highlight_color_2");
    highlightColor3              = getColor("highlight_color_3");
    highlightColor4              = getColor("highlight_color_4");
    clickAlpha                   = getAlpha("click_alpha");
    clickColor                   = getColor("click_color", clickAlpha);
    progressAlpha                = getAlpha("progress_alpha");
    progressColor                = getColor("progress_color", progressAlpha);
    scrollBarColor               = getColor("scrollbar_color");
    scrollBarWallColor           = getColor("scrollbar_wall_color");
    separatorAlpha               = getAlpha("separator_alpha");
    separatorColor               = getColor("separator_color", separatorAlpha);
    textSeparatorColor           = getColor("text_separator_color");
    selectedTextColor            = getColor("selection_text_color");
    selectedValueTextColor       = getColor("selection_value_text_color");
    inprogressTextColor          = getColor("inprogress_text_color");
    invalidTextColor             = getColor("invalid_text_color");
    clickTextColor               = getColor("click_text_color");
    tableBorderColor             = getColor("table_border_color");
    tableBGAlpha                 = getAlpha("table_bg_alpha");
    tableBGColor                 = getColor("table_bg_color", tableBGAlpha);
    sectionTextColor             = getColor("table_section_text_color");
    infoTextColor                = getColor("table_info_text_color");
    warningTextColor             = getColor("warning_text_color");
    healthyRamTextColor          = getColor("healthy_ram_text_color");
    neutralRamTextColor          = getColor("neutral_ram_text_color");
    badRamTextColor              = getColor("bad_ram_text_color");
    trackBarSliderColor          = getColor("trackbar_slider_color");
    trackBarSliderBorderColor    = getColor("trackbar_slider_border_color");
    trackBarSliderMalleableColor = getColor("trackbar_slider_malleable_color");
    trackBarFullColor            = getColor("trackbar_full_color");
    trackBarEmptyColor           = getColor("trackbar_empty_color");

    s2HighlightColor1            = getColor("s2_highlight_color_1");
    s2HighlightColor2            = getColor("s2_highlight_color_2");
    s2HighlightColor3            = getColor("s2_highlight_color_3");
    s2HighlightColor3Deep        = getColor("s2_highlight_color_3_deep");
    s2HighlightColor4            = getColor("s2_highlight_color_4");
    s2HighlightColor4Deep        = getColor("s2_highlight_color_4_deep");
    s2AltHighlightColor1         = getColor("s2_alt_highlight_color_1");
    s2AltHighlightColor2         = getColor("s2_alt_highlight_color_2");
    s2AltHighlightColor3         = getColor("s2_alt_highlight_color_3");
    s2AltHighlightColor3Deep     = getColor("s2_alt_highlight_color_3_deep");
    s2AltHighlightColor4         = getColor("s2_alt_highlight_color_4");
    s2AltHighlightColor4Deep     = getColor("s2_alt_highlight_color_4_deep");
    s2TableBorderColor1          = getColor("s2_table_border_color_1");
    s2TableBorderColor2          = getColor("s2_table_border_color_2");
    s2TableBorderColor3          = getColor("s2_table_border_color_3");
    s2TableBorderColor3Deep      = getColor("s2_table_border_color_3_deep");
    s2TableBorderColor4          = getColor("s2_table_border_color_4");
    s2TableBorderColor4Deep      = getColor("s2_table_border_color_4_deep");
    s2WidgetBorderColor1         = getColor("s2_widget_border_color_1");
    s2WidgetBorderColor2         = getColor("s2_widget_border_color_2");
    s2WidgetBorderColor3         = getColor("s2_widget_border_color_3");
    s2WidgetBorderColor3Deep     = getColor("s2_widget_border_color_3_deep");
    s2WidgetBorderColor4         = getColor("s2_widget_border_color_4");
    s2WidgetBorderColor4Deep     = getColor("s2_widget_border_color_4_deep");
    s2RadioRingColor             = getColor("s2_radio_ring_color");
    s2RadioSelectedColor         = getColor("s2_radio_selected_color");
    s2RadioInprogressColor       = getColor("s2_radio_inprogress_color");
    s2RadioInnerColor            = getColor("s2_radio_inner_color");
    s2ToggleOnColor              = getColor("s2_toggle_on_color");
    s2ToggleOffColor             = getColor("s2_toggle_off_color");
    s2ToggleCircleColor          = getColor("s2_toggle_circle_color");
    s2ToggleLockedCircleColor    = getColor("s2_toggle_locked_circle_color");
}


// Adds any missing default keys to theme.ini and returns its data as written (the same
// as reading the file back: the saver writes exactly the key=value lines the parser reads).
static std::map<std::string, std::map<std::string, std::string>> initializeThemeData(const std::string& themeIniPath);

void initializeTheme(const std::string& themeIniPath) {
    initializeThemeData(themeIniPath);
}

static std::map<std::string, std::map<std::string, std::string>> initializeThemeData(const std::string& themeIniPath) {
    auto themeData = ult::getParsedDataFromIniFile(themeIniPath);
    auto& themeSection = themeData[ult::THEME_STR];
    bool needsUpdate = false;

    const bool hasThemeSection = ult::isFile(themeIniPath) && (themeData.count(ult::THEME_STR) > 0);
    for (size_t i = 0; i < tsl::defaultThemeSettingsCount; ++i) {
        const auto& setting = tsl::defaultThemeSettings[i];
        if (!hasThemeSection || themeSection.count(setting.key) == 0) {
            themeSection[setting.key] = setting.value;
            needsUpdate = true;
        }
    }

    if (needsUpdate)
        ult::saveIniFileData(themeIniPath, themeData);
    if (!ult::isDirectory(ult::THEMES_PATH))
        ult::createDirectory(ult::THEMES_PATH);
    return themeData;
}


namespace gfx {
        
    // Updated thread-safe calculateStringWidth function
    float calculateStringWidth(const std::string& originalString, const float fontSize, const bool monospace) {
        if (originalString.empty() || !FontManager::isInitialized()) {
            return 0.0f;
        }
        
        // Thread-safe translation cache access
        std::string text;
        {
            std::shared_lock<std::shared_mutex> readLock(s_translationCacheMutex);
            auto translatedIt = ult::translationCache.find(originalString);
            if (translatedIt != ult::translationCache.end()) {
                text = translatedIt->second;
            } else {
                // Don't insert anything, just fallback to original string
                text = originalString;
            }
        }
        
        // CRITICAL: Use the same data types as drawString
        s32 maxWidth = 0;
        s32 currentLineWidth = 0;
        ssize_t codepointWidth;
        u32 currCharacter = 0;
        
        // Convert fontSize to u32 to match drawString behavior
        const u32 fontSizeInt = static_cast<u32>(fontSize);
        
        auto itStrEnd = text.cend();
        auto itStr = text.cbegin();
        
        // Fast ASCII check
        bool isAsciiOnly = true;
        for (unsigned char c : text) {
            if (c > 127) {
                isAsciiOnly = false;
                break;
            }
        }
        
        while (itStr != itStrEnd) {
            // Decode UTF-8 codepoint
            if (isAsciiOnly) {
                currCharacter = static_cast<u32>(*itStr);
                codepointWidth = 1;
            } else {
                codepointWidth = decode_utf8(&currCharacter, reinterpret_cast<const u8*>(&(*itStr)));
                if (codepointWidth <= 0) break;
            }
            
            itStr += codepointWidth;
            
            // Handle newlines
            if (currCharacter == '\n') {
                maxWidth = std::max(currentLineWidth, maxWidth);
                currentLineWidth = 0;
                continue;
            }
            
            // Use u32 fontSize to match drawString - now thread-safe
            std::shared_ptr<FontManager::Glyph> glyph = FontManager::getOrCreateGlyph(currCharacter, monospace, fontSizeInt);
            if (!glyph) continue;
            
            // CRITICAL: Use the same calculation as drawString
            currentLineWidth += static_cast<s32>(glyph->xAdvance * glyph->currFontSize);
        }
        
        // Final width calculation
        maxWidth = std::max(currentLineWidth, maxWidth);
        return static_cast<float>(maxWidth);
    }
// Each part between the tags is a drawString of its own, in its color and style
std::pair<s32, s32> Renderer::drawTextRuns(const std::string& text, s32 x, s32 y, u32 fontSize, Color defaultColor,
                                           const Color* specialColor, const std::vector<std::string>* specialSymbols,
                                           bool highlight, bool notification, bool draw) {
    const s32 startX = x;
    s32  height = 0;
    bool inside = false;   // (highlight) in parentheses
    std::string part;

    const auto drawPart = [&](const Color& color, bool plain) {
        const auto size = drawString(part, false, x, y, fontSize, color, 0, draw, plain ? specialColor : nullptr,
                                     plain ? specialSymbols : nullptr, plain && highlight ? '(' : 0,
                                     plain && highlight ? ')' : 0, notification);
        x += size.first;
        height = std::max(height, size.second);
    };

    forEachTextRun(text, [&](const char* start, size_t len, const TextStyle& style) {
        part.assign(start, len);
        const size_t closing = highlight ? part.find_last_of("()") : std::string::npos;
        const bool insideAfter = closing == std::string::npos ? inside : part[closing] == '(';
        const bool outlineWas = s_glyphOutline;
        s_glyphOutline = outlineWas || style.bold;
        s_glyphItalic  = style.italic;
        if (style.rgba) {
            // (8 bits where the frame has them, else the nearest Color)
            Color color(px8::nearest4(style.rgba));
            color.a = defaultColor.a;
            const FullColor full((style.rgba & 0xFFFFFFu) | (color.a * 17u) << 24);
            withFullColor(full, [&](const Color&) { drawPart(color, false); });
        } else {
            if (inside) {   // the parentheses were opened before the tag
                const size_t end = std::min(part.find(')'), part.size());
                const std::string rest = part.substr(end);
                part.resize(end);
                drawPart(*specialColor, false);
                part = rest;
            }
            const std::string& name = ult::CAPITAL_ULTRAHAND_PROJECT_NAME;
            for (size_t at; notification && (at = part.find(name)) != std::string::npos;) {
                const std::string rest = part.substr(at + name.size());
                part.resize(at);
                drawPart(defaultColor, true);
                part = name;
                if (draw) {
                    Color ultra = logoColor1, hand = ult::useUniformLogo ? logoColor1 : logoColor2;
                    ultra.a = hand.a = defaultColor.a;
                    x = elm::drawDynamicUltraText(this, x, y, fontSize, ultra, true);
                    part = ult::SPLIT_PROJECT_NAME_2;
                    drawPart(hand, false);
                } else {
                    drawPart(defaultColor, false);
                }
                part = rest;
            }
            drawPart(defaultColor, true);
        }
        inside = insideAfter;
        s_glyphOutline = outlineWas;
        s_glyphItalic  = false;
    });
    return {x - startX, height};
}

}

namespace hlp {

    /**
     * @brief Toggles focus between the Tesla overlay and the rest of the system
     *
     * @param enabled Focus Tesla?
     */
    void requestForeground(bool enabled, bool updateGlobalFlag) {
        if (updateGlobalFlag) {
            ult::currentForeground.store(enabled, std::memory_order_release);

            /* Intentional foreground transitions arm/cancel the re-assert
             * burst consumed by the background poller.
             *
             * Acquire (enabled): if the overlay is shown while a suspended
             * title is being resumed from HOME (HOME pressed again, or the
             * game re-selected), am re-arms the game's input focus AFTER
             * this call, clobbering the hidsysEnableAppletToGetInput(false)
             * claim below — input then reaches both the game and the
             * overlay. The burst re-asserts the claim for a short window so
             * the overlay always ends up with exclusive input.
             *
             * Release (!enabled): cancel any active burst immediately so a
             * queued re-assert can never re-steal input after the overlay
             * hides/closes.
             *
             * Internal re-asserts pass updateGlobalFlag=false and therefore
             * never re-arm the window (no self-perpetuation). */
            ult::foregroundReassertStartTick.store(
                enabled ? armGetSystemTick() : 0, std::memory_order_release);
        }
    #ifdef ULTRAHAND_OUNCE_BACKEND
        // Input only, as on Switch 1: the overlay stays as shown or hidden as it is
        // (uhBackendSetVisible, from show / hide).
        uhBackendSetInputClaimed(enabled);
        return;
    #endif

        u64 applicationAruid = 0, appletAruid = 0;

    #if 0 && USING_LIVE_LOGGING_DIRECTIVE   // (input-routing diagnostic, off: set the 0 to 1 to log it)
        // Live log (live_logging on): every system applet process running (0100000000001000-10FF),
        // marked with whether this claim covers it, and the application. Intentional calls only
        // (open / hide), not the background re-asserts.
        if (ult::glassLog && updateGlobalFlag) {
            char line[480];
            int n = snprintf(line, sizeof(line), "input %s:", enabled ? "claim (overlay shown)" : "release (overlay hidden)");
            for (u64 programId = 0x0100000000001000UL; programId <= 0x01000000000010FFUL && n < (int)sizeof(line) - 40; programId++) {
                u64 pid = 0;
                if (R_FAILED(pmdmntGetProcessId(&pid, programId)) || pid == 0) continue;
                const bool covered = programId < 0x0100000000001020UL || programId == 0x0100000000001042ULL;
                n += snprintf(line + n, sizeof(line) - n, " %03lx=pid %lu%s", (unsigned long)(programId & 0xFFF),
                              (unsigned long)pid, covered ? "" : " (NOT covered)");
            }
            u64 apid = 0, atid = 0;
            pmdmntGetApplicationProcessId(&apid);
            if (apid) {
                const bool infoUp = serviceIsActive(pminfoGetServiceSession());
                if (infoUp || R_SUCCEEDED(pminfoInitialize())) {
                    pminfoGetProgramId(&atid, apid);
                    if (!infoUp) pminfoExit();
                }
            }
            if (n < (int)sizeof(line) - 40)
                snprintf(line + n, sizeof(line) - n, " | application pid %lu (%016lx)", (unsigned long)apid, (unsigned long)atid);
            ult::glass::live::log("%s", line);

            // The newest applet events of the play-event log (which applet came to / left the front),
            // oldest first: applet id, program id (low 12 bits), event (0 launch, 1/5/6 exit, 2 in
            // focus, 3/4 out of focus).
            const bool pdmUp = serviceIsActive(pdmqryGetServiceSession());
            if (pdmUp || R_SUCCEEDED(pdmqryInitialize())) {
                s32 total = 0, first = 0, last = 0;
                static PdmPlayEvent ev[16];
                s32 out = 0;
                if (R_SUCCEEDED(pdmqryGetAvailablePlayEventRange(&total, &first, &last)) && total > 0 &&
                    R_SUCCEEDED(pdmqryQueryPlayEvent(last - 15 < first ? first : last - 15, ev, 16, &out))) {
                    n = snprintf(line, sizeof(line), "  play events:");
                    for (s32 i = 0; i < out && n < (int)sizeof(line) - 24; ++i) {
                        if (ev[i].play_event_type != PdmPlayEventType_Applet) continue;
                        const auto& a = ev[i].event_data.applet;
                        const u64 t = ((u64)a.program_id[0] << 32) | a.program_id[1];
                        n += snprintf(line + n, sizeof(line) - n, " [app%u %03lx e%u]", a.applet_id,
                                      (unsigned long)(t & 0xFFF), a.event_type);
                    }
                    ult::glass::live::log("%s", line);
                }
                if (!pdmUp) pdmqryExit();
            }
        }
    #endif

        pmdmntGetApplicationProcessId(&applicationAruid);
        // Release with the game or HOME in front (the play-event log's newest "in focus"): input back to
        // the game and the two system applets (HOME menu 000, overlay applet 00c) only. Library applets
        // keep what the claim set (no input); the system gives one its input when it comes to the
        // front. Given back to all of them, one alive in the background got the controls too: Super
        // Mario 3D All-Stars' offline web applet (00f) behind Galaxy, whose hidden Select menu then
        // moved with up/down (ticking, in the game or at HOME) until it came to the front once.
        // A library applet in front, or unknown: all of them, as before.
        bool applets = true;
        if (!enabled) {
            const int front = ult::glass::frontApplet();
            applets = front != AppletId_application && front != AppletId_SystemAppletMenu;
        }

        for (u64 programId = 0x0100000000001000UL; programId < 0x0100000000001020UL; programId++) {
            if (!applets && programId != 0x0100000000001000UL && programId != 0x010000000000100CUL) continue;
            // Reset each iteration: pmdmnt leaves the out-param untouched on
            // failure, so a stale aruid from a previous hit would otherwise
            // trigger ~30 redundant hidsys IPC calls per invocation.
            appletAruid = 0;
            pmdmntGetProcessId(&appletAruid, programId);

            if (appletAruid != 0)
                hidsysEnableAppletToGetInput(!enabled, appletAruid);
        }

        // On newer HOS versions the Shop library-applet slot can use systemWeb
        // (0100000000001042), outside the legacy 1000-101F applet range.
        appletAruid = 0;
        if (applets) pmdmntGetProcessId(&appletAruid, 0x0100000000001042ULL);
        if (appletAruid != 0)
            hidsysEnableAppletToGetInput(!enabled, appletAruid);

        // Only touch the application's input permission when an application
        // actually exists.  With no game running applicationAruid stays 0,
        // and the unguarded call would momentarily DISABLE input for aruid 0
        // — the overlay's own input context — until the final call below
        // re-enables it.  Harmless-looking as a one-shot, but any repeated
        // caller (foreground re-assert burst) turns it into constant input
        // strobing that visibly halts overlay navigation.
        if (applicationAruid != 0)
            hidsysEnableAppletToGetInput(!enabled, applicationAruid);

        hidsysEnableAppletToGetInput(true, 0);
    }

    namespace ini {
        /**
         * @brief Unparses ini data into a string
         *
         * @param iniData Ini data
         * @return Ini string
         */
        std::string unparseIni(const IniData &iniData) {
            std::string result;
            bool addSectionGap = false;
        
            for (const auto &section : iniData) {
                if (addSectionGap) {
                    result += '\n';
                }
                result += '[' + section.first + "]\n";
                for (const auto &keyValue : section.second) {
                    result += keyValue.first + '=' + keyValue.second + '\n';
                }
                addSectionGap = true;
            }
        
            return result;
        }
    }

    /**
     * @brief Encodes key codes into a combo string
     *
     * @param keys Key codes
     * @return Combo string
     */
    std::string keysToComboString(u64 keys) {
        if (keys == 0) return {};  // Early return for empty input
    
        std::string result;
        bool first = true;
    
        for (const auto &keyInfo : ult::KEYS_INFO) {
            if (keys & keyInfo.key) {
                if (!first) {
                    result += "+";
                }
                result += keyInfo.name;
                first = false;
            }
        }
    
        return result;
    }

    // Function to load key combo mappings from both overlays.ini and packages.ini
    void loadEntryKeyCombos() {
        std::lock_guard<std::mutex> lock(comboMutex);
        ult::g_entryCombos.clear();
    
        // Load overlay combos from overlays.ini
        auto overlayData = ult::getParsedDataFromIniFile(ult::OVERLAYS_INI_FILEPATH);
        std::string fullPath;
        u64 keys;

        std::vector<std::string> modeList, comboList;
        for (auto& [fileName, settings] : overlayData) {
            fullPath = ult::OVERLAY_PATH + fileName;
    
            // 1) main key_combo
            if (auto it = settings.find(ult::KEY_COMBO_STR); it != settings.end() && !it->second.empty()) {
                keys = hlp::comboStringToKeys(it->second);
                if (keys) ult::g_entryCombos[keys] = { fullPath, "" };
            }
    
            // 2) per-mode combos
            auto modesIt = settings.find("mode_args");
            auto argsIt  = settings.find("mode_combos");
            if (modesIt != settings.end()) {
                modeList  = ult::splitIniList(modesIt->second);
                comboList = (argsIt != settings.end())
                               ? ult::splitIniList(argsIt->second)
                               : std::vector<std::string>();
                if (comboList.size() < modeList.size())
                    comboList.resize(modeList.size());
    
                for (size_t i = 0; i < modeList.size(); ++i) {
                    const std::string& comboStr = comboList[i];
                    if (comboStr.empty()) continue;
                    keys = hlp::comboStringToKeys(comboStr);
                    if (!keys) continue;
                    // launchArg is the *mode* (i.e. modeList[i])
                    ult::g_entryCombos[keys] = { fullPath, modeList[i] };
                }
            }
        }
    
        // Load package combos from packages.ini
        auto packageData = ult::getParsedDataFromIniFile(ult::PACKAGES_INI_FILEPATH);
        for (auto& [packageName, settings] : packageData) {
            // Only handle main key_combo for packages (no modes for packages)
            if (auto it = settings.find(ult::KEY_COMBO_STR); it != settings.end() && !it->second.empty()) {
                keys = hlp::comboStringToKeys(it->second);
                if (keys) ult::g_entryCombos[keys] = { ult::OVERLAY_PATH + "ovlmenu.ovl", "--package " + packageName};
            }
        }
    }
}

namespace impl {
    /**
     * @brief Extract values from Tesla settings file
     *
     */
    void parseOverlaySettings() {
        const auto section = ult::getKeyValuePairsFromSection(
            ult::ULTRAHAND_CONFIG_INI_PATH, ult::ULTRAHAND_PROJECT_NAME);
    
        auto getBool = [&](const char* key, bool def = false) -> bool {
            auto it = section.find(key);
            if (it == section.end() || it->second.empty()) return def;
            return it->second != ult::FALSE_STR;
        };
        auto getStr = [&](const char* key, const char* def = "") -> std::string {
            auto it = section.find(key);
            return (it != section.end() && !it->second.empty()) ? it->second : def;
        };
    
        // Key combo — ultrahand first, tesla as fallback
        u64 decodedKeys = hlp::comboStringToKeys(getStr(ult::KEY_COMBO_STR.c_str()));
        if (!decodedKeys)
            decodedKeys = hlp::comboStringToKeys(
                ult::parseValueFromIniSection(ult::TESLA_CONFIG_INI_PATH, ult::TESLA_STR, ult::KEY_COMBO_STR));
        if (decodedKeys) tsl::cfg::launchCombo = decodedKeys;
    
        ult::currentWallpaperName = getStr("current_wallpaper");   // its black level: wallpaper.ini

        // Datetime format
        ult::datetimeFormat = getStr("datetime_format", ult::DEFAULT_DT_FORMAT.c_str());
        ult::removeQuotes(ult::datetimeFormat);
        if (ult::datetimeFormat.empty()) ult::datetimeFormat = ult::DEFAULT_DT_FORMAT;
    
        // Language
        std::string lang = getStr(ult::DEFAULT_LANG_STR.c_str(), "en");
        if (lang.empty()) lang = "en";
    
        #ifdef UI_OVERRIDE_PATH
        {
            std::string UI_PATH = UI_OVERRIDE_PATH;
            ult::preprocessPath(UI_PATH);
            ult::createDirectory(UI_PATH);
            const std::string langOverride = UI_PATH + "lang/" + lang + ".json";
            if (ult::isFile(UI_PATH + "theme.ini"))      ult::THEME_CONFIG_INI_PATH = UI_PATH + "theme.ini";
            if (ult::isFile(UI_PATH + "wallpaper.rgba")) ult::WALLPAPER_PATH        = UI_PATH + "wallpaper.rgba";
            // An animated wallpaper.uaw in the folder wins over wallpaper.rgba (if it can't
            // be played the still one is used). Its animated.cache goes in this folder's cache/.
            const bool ownStill = ult::WALLPAPER_PATH.size() > UI_PATH.size() && ult::WALLPAPER_PATH.compare(0, UI_PATH.size(), UI_PATH) == 0;
            if (ult::isFile(UI_PATH + "wallpaper.uaw"))  ult::WALLPAPER_ANIM_OVERRIDE   = UI_PATH + "wallpaper.uaw";
            // The overlay's own wallpaper: Ultrahand's per-wallpaper Light / Color values
            // (wallpaper.ini [<current_wallpaper>]) belong to another picture.
            if (ownStill || !ult::WALLPAPER_ANIM_OVERRIDE.empty()) ult::currentWallpaperName.clear();
            if (ult::isFile(langOverride))               ult::loadTranslationsFromJSON(langOverride);
        }
        #endif
    
        // Behavior flags — shared across all overlays
        ult::useLaunchCombos        = getBool("launch_combos",        true);
        //ult::useLaunchRecall        = getBool("launch_recall",        true);
        ult::useNotifications       = getBool("notifications",        true);
        ult::useNotificationsHotkey = getBool("notifications_hotkey", true);
        ult::useSwitch2Notifications = getBool("notifications_switch_2_style", true);
        ult::useCompactNotifications = getBool("notifications_compact_size",   ult::COMPACT_NOTIFICATIONS_DEFAULT);
        ult::silenceNotifications   = getBool("silence_notifications");
        ult::useSoundEffects        = getBool("sound_effects",        true);
        // Haptics default to the pre-2.6.0 "haptic_feedback" value (otherwise button off, touch on)
        ult::useButtonHaptics       = getBool("button_haptics", getBool("haptic_feedback"));
        ult::useTouchHaptics        = getBool("touch_haptics",  getBool("haptic_feedback", true));
        ult::useAutoNTPSync         = getBool("auto_ntp_sync",        true);
        {
            const std::string mode = getStr("master_volume_mode", "both");
            ult::masterVolumeMode.store(mode == "handheld" ? ult::MasterVolumeHandheld :
                                        mode == "docked"   ? ult::MasterVolumeDocked : ult::MasterVolumeBoth,
                                        std::memory_order_release);
        }
        {
            const std::string mv = getStr("master_volume");
            ult::savedMasterVolume.store(ult::isValidNumber(mv) ? std::clamp(ult::stoi(mv), 0, 150) : -1,
                                         std::memory_order_release);
        }
        ult::useStickNavigation     = getBool("stick_navigation",     true);
        ult::useSwipeToOpen         = getBool("swipe_to_open",        true);
        ult::useTextBorder          = getBool("text_border",          true);
        ult::useOpaqueScreenshots   = getBool("opaque_screenshots",   true);
    
        // max_notifications — uncapped by default
        {
            const std::string maxStr = getStr("max_notifications");
            const int cap = tsl::NotificationPrompt::MAX_VISIBLE;
            tsl::maxNotifications = maxStr.empty() ? cap : std::max(1, std::min(ult::stoi(maxStr), cap));
        }

        // swipe_offset — optional deadzone calibration for swipe-to-open.
        // Shifts the swipe start zone this many pixels inward from the screen
        // edge (leftward when opening from the right edge).  Read-only: it is
        // only honored if the user added it to config.ini themselves and is
        // never written back.  Default 0; clamped to half the screen width.
        {
            const std::string offStr = getStr("swipe_offset", "0");
            ult::swipeOffset = std::max(0, std::min(ult::stoi(offStr), 640));
        }
    
        // Widget / display flags — shared
        ult::hideClock              = getBool("hide_clock");
        ult::hideBattery            = getBool("hide_battery",            true);
        ult::hidePCBTemp            = getBool("hide_pcb_temp",           true);
        ult::hideSOCTemp            = getBool("hide_soc_temp",           true);
        ult::dynamicWidgetColors    = getBool("dynamic_widget_colors",   true);
        ult::dynamicWidgetBorder    = getBool("dynamic_widget_border",   false);
        ult::hideWidgetBackdrop     = getBool("hide_widget_backdrop");
        ult::hideWidgetBorder       = getBool("hide_widget_border");
        ult::centerWidgetAlignment  = getBool("center_widget_alignment", true);
        ult::extendedWidgetBackdrop = getBool("extended_widget_backdrop", true); // inverted: true = off
        ult::useDynamicLogo         = getBool("dynamic_logo",            false);
        ult::useUniformLogo         = getBool("uniform_logo",            false);
        ult::useSwitch2Style        = getBool("switch_2_style",          false);
        ult::useFrostedGlass        = getBool("frosted_glass",           false);
        ult::useGlassLayer          = getBool("full_color_glass",        true);
        ult::glassDarkness          = static_cast<u8>(std::max(0, std::min(ult::stoi(getStr("glass_darkness", ult::to_string(ult::kGlassDarknessDefault).c_str())), 12)));
        ult::glassBlurRadius        = static_cast<u8>(std::max(1, std::min(ult::stoi(getStr("glass_blur_radius", "1")), 7)));
    #if USING_LIVE_LOGGING_DIRECTIVE
        {   const std::string v = getStr("live_logging", "0");
            ult::glassLog = !v.empty() && (v[0] == '1' || v[0] == 't' || v[0] == 'T'); }
    #endif
        ult::useDynamicTableColors  = getBool("dynamic_tables",          true);
        ult::useSelectionBG         = getBool("selection_bg",            true);
        ult::useSelectionText       = getBool("selection_text");
        ult::useSelectionValue      = getBool("selection_value");
        ult::useBottomLine          = getBool("bottom_line",             false);
        ult::useUltrahandVersion    = getBool("ultrahand_version",       false);
        ult::useDividerLines        = getBool("divider_lines",           false);
        ult::useEdgeLine            = getBool("edge_line",               false);
    
        #if IS_LAUNCHER_DIRECTIVE
        // Launcher-only vars that live in ult:: or global scope — readable here
        hideHidden               = getBool("hide_hidden");
        ult::usePageSwap         = getBool("page_swap");
        ult::useRightAlignment   = getBool("right_alignment");
        #endif
    
        // Notifications flag file
        if (ult::useNotifications) {
            if (!ult::isFile(ult::NOTIFICATIONS_FLAG_FILEPATH))
                if (FILE* f = fopen(ult::NOTIFICATIONS_FLAG_FILEPATH.c_str(), "w")) fclose(f);
        } else {
            ult::deleteFileOrDirectory(ult::NOTIFICATIONS_FLAG_FILEPATH);
        }
    
        // Theme and language
        STARTUP_MARK("  settings: config.ini + flags");
        const std::string langFile = ult::LANG_PATH + lang + ".json";
        if (ult::isFile(langFile)) ult::parseLanguage(langFile);
        else ult::reinitializeLangVars();
        STARTUP_MARK("  settings: language");
    
        // theme.ini read once: initializeTheme()'s completed data goes straight to the colours
        tsl::initializeThemeVarsFrom(tsl::initializeThemeData(ult::THEME_CONFIG_INI_PATH));
        STARTUP_MARK("  settings: theme");

        s_parsedSettingsHash = hashSettingsSection(section);
    }
}

// Max notifications (Max Slots; NotificationPrompt::MAX_VISIBLE: uncapped)
int maxNotifications = NotificationPrompt::MAX_VISIBLE;



// Returns true for scripts where every character is a standalone word unit
static bool isWordPerCharScript(u32 cp) {
    return (cp >= 0x1100  && cp <= 0x11FF)  // Hangul Jamo
        || (cp >= 0x2E80  && cp <= 0x2FFF)  // CJK radicals, Kangxi
        || (cp >= 0x3000  && cp <= 0x303F)  // CJK symbols & punctuation
        || (cp >= 0x3040  && cp <= 0x30FF)  // Hiragana + Katakana
        || (cp >= 0x3100  && cp <= 0x318F)  // Bopomofo + Hangul compat jamo
        || (cp >= 0x3200  && cp <= 0x33FF)  // Enclosed/compat CJK
        || (cp >= 0x3400  && cp <= 0x4DBF)  // CJK extension A
        || (cp >= 0x4E00  && cp <= 0x9FFF)  // CJK unified ideographs
        || (cp >= 0xA000  && cp <= 0xA4FF)  // Yi
        || (cp >= 0xA960  && cp <= 0xA97F)  // Hangul Jamo extended A
        || (cp >= 0xAC00  && cp <= 0xD7FF)  // Hangul syllables + Jamo extended B
        || (cp >= 0xF900  && cp <= 0xFAFF)  // CJK compatibility ideographs
        || (cp >= 0xFE30  && cp <= 0xFE4F)  // CJK compatibility forms
        || (cp >= 0x20000 && cp <= 0x2A6DF) // CJK extension B
        || (cp >= 0x2A700 && cp <= 0x2CEAF) // CJK extensions C/D/E
        || (cp >= 0x2CEB0 && cp <= 0x2EBEF) // CJK extension F
        || (cp >= 0x30000 && cp <= 0x3134F); // CJK extension G
}

static bool isLineStartForbidden(u32 cp) {
    switch (cp) {
        case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E:
        case 0xFF1A: case 0xFF1B: case 0xFF01: case 0xFF1F:
        case 0x30FB: case 0xFF65: case 0xFF09: case 0x3015:
        case 0x3011: case 0x3009: case 0x300B: case 0x3003:
        case 0x300D: case 0x300F: case 0x2026: case 0x2014:
        case 0xFF5D: case 0x30FC:
            return true;
        default:
            return false;
    }
}

std::vector<std::string> wrapText(
    const std::string& text,
    float maxWidth,
    const std::string& wrappingMode,
    bool useIndent,
    const std::string& indent,
    float indentWidth,
    size_t fontSize
) {
    // Hard line breaks: wrap each '\n' / "\\n"-separated segment independently
    // and emit its lines back-to-back.  Without this, char/word wrapping
    // carries the current line straight across an embedded newline —
    // calculateStringWidth() resets its running width at '\n', so the line
    // never overflows at the break and the returned "wrapped line" still
    // contains the newline.  Callers position rows one line-height apart while
    // drawString() renders that embedded newline as an extra visual row,
    // making the tail of an auto-wrapped line overlap the first characters of
    // the following '\n'-broken line (reported with wrapping_mode=char + zh).
    {
        size_t nlPos        = text.find('\n');
        const size_t escPos = text.find("\\n");
        size_t skip         = 1;
        if (escPos != std::string::npos && (nlPos == std::string::npos || escPos < nlPos)) {
            nlPos = escPos;
            skip  = 2;
        }
        if (nlPos != std::string::npos) {
            std::vector<std::string> lines = wrapText(text.substr(0, nlPos), maxWidth,
                                                      wrappingMode, useIndent, indent,
                                                      indentWidth, fontSize);
            if (lines.empty()) lines.emplace_back();  // preserve blank lines (e.g. leading "\nfoo")
            // Note: deliberately no symmetric "if (rest.empty()) rest.emplace_back()"
            // here. wrapText() only ever returns {} for a literally empty string, and
            // the remainder substring is empty only when this newline is a trailing
            // terminator (nothing after it — end of text). A genuine blank line in the
            // middle of the text (e.g. "foo\n\nbar") always has a non-empty remainder
            // that recurses and contributes its own placeholder via the check above,
            // so it's still preserved correctly. Synthesizing a placeholder here too
            // used to turn every trailing '\n' (e.g. from readListFromFile(...,
            // preserveNewlines=true), which leaves fgets' line terminator on each
            // entry) into a phantom blank row after every single line.
            std::vector<std::string> rest = wrapText(text.substr(nlPos + skip), maxWidth,
                                                     wrappingMode, useIndent, indent,
                                                     indentWidth, fontSize);
            lines.insert(lines.end(), std::make_move_iterator(rest.begin()),
                                      std::make_move_iterator(rest.end()));
            return lines;
        }
    }

    // "auto" — resolve to "char" when the text contains any word-per-character
    // script (CJK ideographs, kana, Hangul, etc.), otherwise "word".  Detection
    // is per-string, so in the same table a translated Asian line wraps per
    // character while an untranslated Latin line still wraps per word.
    std::string resolvedMode = wrappingMode;
    if (wrappingMode == ult::AUTO_STR) {
        resolvedMode = ult::WORD_STR;
        u32 cp;
        auto itAuto = text.cbegin();
        while (itAuto != text.cend()) {
            const ssize_t w = decode_utf8(&cp, reinterpret_cast<const u8*>(&(*itAuto)));
            if (w <= 0) break;
            if (isWordPerCharScript(cp)) {
                resolvedMode = ult::CHAR_STR;
                break;
            }
            itAuto += w;
        }
    }

    if (resolvedMode == ult::NONE_STR || (resolvedMode != ult::CHAR_STR && resolvedMode != ult::WORD_STR))
        return { text };

    std::vector<std::string> wrappedLines;
    bool firstLine = true;
    std::string currentLine;

    auto getLeadingSpaces = [&]() -> size_t {
        if (wrappedLines.empty()) return 0;
        const std::string& s = wrappedLines.back();
        size_t i = 0;
        while (i < s.size() && s[i] == ' ') ++i;
        return i;
    };

    auto pushLine = [&](const std::string& line) {
        if (useIndent && !firstLine) {
            wrappedLines.push_back(
                wrappedLines.back().substr(0, getLeadingSpaces()) + indent + line
            );
        } else {
            wrappedLines.push_back(line);
        }
    };

    auto currentMaxWidth = [&]() -> float {
        if (firstLine) return maxWidth;
        if (!useIndent) return maxWidth - indentWidth;
        const size_t spaces = getLeadingSpaces();
        const float gapWidth = tsl::gfx::calculateStringWidth(
            wrappedLines.empty() ? "" : wrappedLines.back().substr(0, spaces),
            fontSize, false
        );
        return maxWidth - gapWidth - indentWidth;
    };

    // Shared helper: split a UTF-8 range [begin, end) character-by-character
    // with simple trailing-hyphen logic. Used by word mode when a single word
    // is too wide to fit on any line. The char-mode path is handled separately
    // because it needs script-aware needsHyphen and isLineStartForbidden logic
    // that diverges significantly from this simpler version.
    auto splitLongWord = [&](std::string::const_iterator begin,
                              std::string::const_iterator end) {
        auto it = begin;
        while (it != end) {
            u32 cp;
            const ssize_t cw = decode_utf8(&cp, reinterpret_cast<const u8*>(&(*it)));
            if (cw <= 0) break;
            const std::string charStr(it, it + cw);
            if (tsl::gfx::calculateStringWidth(currentLine + charStr, fontSize, false) > currentMaxWidth()
                && !currentLine.empty()) {
                const bool moreRemain = (it + cw) != end;
                pushLine(moreRemain ? currentLine + '-' : currentLine);
                currentLine = charStr;
                firstLine   = false;
            } else {
                currentLine += charStr;
            }
            it += cw;
        }
    };

    if (resolvedMode == ult::CHAR_STR) {
        static constexpr char hyphen = '-';
        u32 prevCharacter     = 0;
        u32 prevPrevCharacter = 0;
        auto itStr            = text.cbegin();
        const auto itStrEnd   = text.cend();

        while (itStr != itStrEnd) {
            u32 currCharacter;
            const ssize_t codepointWidth = decode_utf8(&currCharacter, reinterpret_cast<const u8*>(&(*itStr)));
            if (codepointWidth <= 0) break;

            std::string charStr(itStr, itStr + codepointWidth);
            const bool overflows = tsl::gfx::calculateStringWidth(currentLine + charStr, fontSize, false) > currentMaxWidth();

            if (overflows && !currentLine.empty()) {
                if (isLineStartForbidden(currCharacter)) {
                    pushLine(currentLine + charStr);
                    currentLine.clear();
                } else {
                    const bool needsHyphen = !useIndent
                                          && (prevCharacter != ' ')
                                          && (currCharacter != ' ')
                                          && !isWordPerCharScript(prevCharacter)
                                          && !isWordPerCharScript(currCharacter);
                    if (needsHyphen) {
                        std::string withHyphen = currentLine + hyphen;
                        if (tsl::gfx::calculateStringWidth(withHyphen, fontSize, false) > currentMaxWidth()) {
                            // Back off one codepoint to make room for the hyphen
                            auto it = currentLine.end();
                            while (it != currentLine.begin()) {
                                --it;
                                if ((*it & 0xC0) != 0x80) break;
                            }
                            charStr = std::string(it, currentLine.end()) + charStr;
                            currentLine.erase(it, currentLine.end());
                            withHyphen = (prevPrevCharacter != 0 && prevPrevCharacter != ' ')
                                       ? currentLine + hyphen
                                       : currentLine;
                        }
                        pushLine(withHyphen);
                    } else {
                        pushLine(currentLine);
                    }
                    currentLine = (currCharacter == ' ') ? std::string{} : charStr;
                }
                firstLine = false;
            } else if (!overflows) {
                currentLine += charStr;
            } else {
                // overflows but currentLine is empty — start fresh with this char
                currentLine = charStr;
                firstLine   = false;
            }

            prevPrevCharacter = prevCharacter;
            prevCharacter     = currCharacter;
            itStr += codepointWidth;
        }
    } else { // word mode
        ult::StringStream stream(text);
        std::string currentWord;
        std::string testLine;

        while (stream.getline(currentWord, ' ')) {
            u32 firstCp = 0;
            decode_utf8(&firstCp, reinterpret_cast<const u8*>(currentWord.c_str()));

            if (isWordPerCharScript(firstCp)) {
                // CJK and similar scripts: every character is its own word unit
                auto itW          = currentWord.cbegin();
                const auto itWEnd = currentWord.cend();
                bool firstChar    = true;
                while (itW != itWEnd) {
                    u32 cp;
                    const ssize_t w = decode_utf8(&cp, reinterpret_cast<const u8*>(&(*itW)));
                    if (w <= 0) break;
                    std::string charStr(itW, itW + w);
                    testLine = currentLine;
                    if (firstChar && !testLine.empty()) testLine.push_back(' ');
                    testLine += charStr;
                    if (tsl::gfx::calculateStringWidth(testLine, fontSize, false) > currentMaxWidth()) {
                        if (!currentLine.empty()) {
                            pushLine(isLineStartForbidden(cp) ? currentLine + charStr : currentLine);
                            currentLine = isLineStartForbidden(cp) ? std::string{} : charStr;
                        } else {
                            currentLine = charStr;
                        }
                        firstLine = false;
                    } else {
                        currentLine = testLine;
                    }
                    firstChar = false;
                    itW += w;
                }
            } else {
                testLine = currentLine;
                if (!testLine.empty()) testLine.push_back(' ');
                testLine += currentWord;

                if (tsl::gfx::calculateStringWidth(testLine, fontSize, false) > currentMaxWidth()) {
                    if (!currentLine.empty()) {
                        pushLine(currentLine);
                        currentLine.clear();
                        firstLine = false;
                    }
                    // Word is too wide for any single line — split char-by-char with hyphenation
                    splitLongWord(currentWord.cbegin(), currentWord.cend());
                } else {
                    currentLine.swap(testLine);
                }
            }
        }
    }

    if (!currentLine.empty())
        pushLine(currentLine);

    return wrappedLines;
}


// ── NotificationPrompt out-of-line definitions ───────────────────────────────

static const std::string s_emptyStr;

// Notification icons: any square .rgba of this many px a side (see the icon's loading)
constexpr u32 kNotifIconMinSide = 8;
constexpr u32 kNotifIconMaxSide = 128;

// RGBA8888 (straight) resized: an area average where it shrinks, bilinear where it grows, each
// axis on its own; blended premultiplied, so transparent pixels don't darken the edges.
void gfx::resizeBitmap(const u8* src, u32 sw, u32 sh, u8* dst, u32 dw, u32 dh) {
    if (!sw || !sh || !dw || !dh) return;
    struct Tap { u32 i; float w; };
    // The taps of output position j (of m) from n inputs; at most kMaxTaps
    constexpr u32 kMaxTaps = 20;
    const auto taps = [](u32 n, u32 m, u32 j, Tap* t) -> u32 {
        const float scale = static_cast<float>(n) / static_cast<float>(m);
        u32 c = 0;
        if (scale > 1.0f) {
            const float a = static_cast<float>(j) * scale, b = a + scale;
            for (u32 i = static_cast<u32>(a); i < n && static_cast<float>(i) < b && c < kMaxTaps; ++i) {
                const float w = std::min(b, static_cast<float>(i + 1)) - std::max(a, static_cast<float>(i));
                if (w > 0.0f) t[c++] = { i, w / scale };
            }
        } else {
            float p = (static_cast<float>(j) + 0.5f) * scale - 0.5f;
            if (p < 0.0f) p = 0.0f;
            u32 i0 = static_cast<u32>(p);
            if (i0 > n - 1) i0 = n - 1;
            const u32 i1 = i0 + 1 < n ? i0 + 1 : i0;
            const float f = p - static_cast<float>(i0);
            t[c++] = { i0, 1.0f - f };
            if (i1 != i0) t[c++] = { i1, f };
        }
        return c;
    };
    std::unique_ptr<float[]> mid(new (std::nothrow) float[static_cast<size_t>(dw) * sh * 4]);
    if (!mid) return;
    Tap t[kMaxTaps];
    for (u32 x = 0; x < dw; ++x) {                      // across: sw -> dw, premultiplied
        const u32 n = taps(sw, dw, x, t);
        for (u32 y = 0; y < sh; ++y) {
            float acc[4] = {};
            for (u32 k = 0; k < n; ++k) {
                const u8* p = src + (static_cast<size_t>(y) * sw + t[k].i) * 4;
                const float a = p[3] * t[k].w;
                acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += a;
            }
            float* m = mid.get() + (static_cast<size_t>(y) * dw + x) * 4;
            m[0] = acc[0]; m[1] = acc[1]; m[2] = acc[2]; m[3] = acc[3];
        }
    }
    for (u32 y = 0; y < dh; ++y) {                      // down: sh -> dh
        const u32 n = taps(sh, dh, y, t);
        for (u32 x = 0; x < dw; ++x) {
            float acc[4] = {};
            for (u32 k = 0; k < n; ++k) {
                const float* m = mid.get() + (static_cast<size_t>(t[k].i) * dw + x) * 4;
                acc[0] += m[0] * t[k].w; acc[1] += m[1] * t[k].w; acc[2] += m[2] * t[k].w; acc[3] += m[3] * t[k].w;
            }
            u8* d = dst + (static_cast<size_t>(y) * dw + x) * 4;
            const float a = acc[3];
            for (u32 c = 0; c < 3; ++c) {
                const float v = a > 0.0f ? acc[c] / a : 0.0f;
                d[c] = static_cast<u8>(std::clamp(v + 0.5f, 0.0f, 255.0f));
            }
            d[3] = static_cast<u8>(std::clamp(a + 0.5f, 0.0f, 255.0f));
        }
    }
}

bool NotificationPrompt::hasActiveFile(std::string_view fname) const {
    if (fname.empty()) return false;
    if (isStale()) return false;
    std::lock_guard<std::mutex> lg(state_mutex_);
    for (int i = 0; i < maxNotifications; ++i)
        if ((slots_[i].flags & SLOT_ACTIVE) && slots_[i].data.fileName == fname) return true;
    return false;
}

int NotificationPrompt::updatableFiles(std::string* out, int max) const {
    if (isStale()) return 0;
    std::lock_guard<std::mutex> lg(state_mutex_);
    int n = 0;
    for (int i = 0; i < maxNotifications && n < max; ++i)
        if ((slots_[i].flags & SLOT_ACTIVE) && slots_[i].data.update && !slots_[i].data.fileName.empty())
            out[n++] = slots_[i].data.fileName;
    return n;
}

void NotificationPrompt::applyUpdate(const std::string& fname, const std::string* text, const std::string* title,
                                     bool live, bool sound) {
    if (fname.empty() || isStale()) return;
    std::lock_guard<std::mutex> lg(state_mutex_);
    const u64 now = ult::nowNs();
    for (int i = 0; i < maxNotifications; ++i) {
        Slot& slot = slots_[i];
        if (!(slot.flags & SLOT_ACTIVE) || !slot.data.update || slot.data.fileName != fname) continue;

        if (!text) {
            // Its writer is done with it
            if (slot.data.state != PromptState::FadingOut) startFadeOut(slot.data, now);
            return;
        }
        applyLiveText_NoLock(slot, *text, title, live, sound, now);   // (sound: the final text's own "silent")
        return;
    }
}

void NotificationPrompt::applyLiveText_NoLock(Slot& slot, const std::string& text, const std::string* title,
                                              bool live, bool sound, u64 now) {
    if (!live) {
        // Its final text: no longer live, and its time starts now
        slot.data.update   = false;
        slot.data.expireNs = slot.data.durationMs == 0 ? UINT64_MAX
                           : now + static_cast<u64>(slot.data.durationMs) * 1'000'000ULL;
        if (sound) {
            triggerNotificationSound.store(true, std::memory_order_release);
            signalSound();
        }
    }
    if (text == slot.data.text && (!title || *title == slot.data.title)) return;

    slot.data.lastChangeNs = now;
    slot.data.text = text;
    if (title) slot.data.title = *title;
    // Measured and wrapped again; the ones below move if its height changed
    slot.height  = 0;
    slot.linesOk = false;
    repackSlots_NoLock(now);
}

u32 NotificationPrompt::showLive(const std::string& msg, size_t fontSize, const std::string& title,
                                 u32 durationMs, bool scroll, bool silent) {
    static std::atomic<u32> s_nextId{1};
    u32 id = s_nextId.fetch_add(1, std::memory_order_relaxed);
    if (id == 0) id = s_nextId.fetch_add(1, std::memory_order_relaxed);   // (0: none)
    show(msg, fontSize, 20, {}, title, durationMs, false, false, true, {}, {}, {},
         silent, true, scroll, id);
    return id;
}

bool NotificationPrompt::liveOp(u32 id, LiveOp op, const std::string* text, const std::string* title, bool sound) {
    if (id == 0 || isStale()) return false;
    if (title && title->empty()) title = nullptr;   // (empty: keeps its title)
    std::lock_guard<std::mutex> lg(state_mutex_);
    const u64 now = ult::nowNs();

    for (int i = 0; i < maxNotifications; ++i) {
        Slot& slot = slots_[i];
        if (!(slot.flags & SLOT_ACTIVE) || slot.data.liveId != id) continue;
        if (slot.data.state == PromptState::FadingOut) return false;   // (dismissed)
        if (op == LiveOp::Dismiss) {
            startFadeOut(slot.data, now);
        } else if (slot.data.update) {   // (finished: no more changes)
            applyLiveText_NoLock(slot, *text, title, op == LiveOp::Update, sound, now);
        }
        return true;
    }

    // Waiting for a slot: changed there (at most MAX_NOTIFS of them)
    bool found = false;
    std::vector<NotifEntry> waiting;
    waiting.reserve(pending_queue_.size());
    while (!pending_queue_.empty()) {
        waiting.push_back(std::move(const_cast<NotifEntry&>(pending_queue_.top())));
        pending_queue_.pop();
    }
    for (auto it = waiting.begin(); it != waiting.end(); ++it) {
        if (it->liveId != id) continue;
        found = true;
        if (op == LiveOp::Dismiss) { waiting.erase(it); break; }
        if (!it->update) break;
        it->text = *text;
        if (title) it->title = *title;
        if (op == LiveOp::Finish) {
            it->update = false;   // (its time and sound start when it is shown)
            it->silent = !sound;
        }
        break;
    }
    for (auto& e : waiting) pending_queue_.push(std::move(e));
    return found;
}

bool NotificationPrompt::updateLive(u32 id, const std::string& text, const std::string& title) {
    return !text.empty() && liveOp(id, LiveOp::Update, &text, &title, false);
}

bool NotificationPrompt::finishLive(u32 id, const std::string& text, const std::string& title, bool sound) {
    return !text.empty() && liveOp(id, LiveOp::Finish, &text, &title, sound);
}

bool NotificationPrompt::dismissLive(u32 id) {
    return liveOp(id, LiveOp::Dismiss, nullptr, nullptr, false);
}

bool NotificationPrompt::isLiveShown(u32 id) const {
    if (id == 0 || isStale()) return false;
    std::lock_guard<std::mutex> lg(state_mutex_);
    for (int i = 0; i < maxNotifications; ++i)
        if ((slots_[i].flags & SLOT_ACTIVE) && slots_[i].data.liveId == id)
            return slots_[i].data.state != PromptState::FadingOut;
    // Waiting for a slot (a copy of the queue: at most MAX_NOTIFS)
    auto waiting = pending_queue_;
    for (; !waiting.empty(); waiting.pop())
        if (waiting.top().liveId == id) return true;
    return false;
}

int NotificationPrompt::findHitSlot_NoLock(s32 tx, s32 ty) const {
    // In windowed mode the layer is offset in touch space; layerEdge already
    // accounts for X.  Subtract layerEdgeY to bring ty into framebuffer-local space.
    // (Not where they are drawn on the whole screen: Renderer::s_wantScreenFrame.)
#ifdef ULTRAHAND_OUNCE_BACKEND
    const bool onScreen = gfx::Renderer::screenFrame();
#else
    constexpr bool onScreen = false;
#endif
    if (!onScreen) ty -= layerEdgeY;
    const s32 left  = onScreen ? 0 : static_cast<s32>(ult::layerEdge);
    const s32 right = left + (onScreen ? 1280 : static_cast<s32>(tsl::cfg::FramebufferWidth));
    for (int i = 0; i < maxNotifications; ++i) {
        const Slot& slot = slots_[i];
        if (!(slot.flags & SLOT_ACTIVE) || slot.data.state == PromptState::Inactive) continue;
        const s32 sy = static_cast<s32>(slot.yCurrent);
        const s32 sh = getEffectiveHeight(slot);
        const s32 sw = slotWidth(slot);
        const s32 sx = ult::useRightAlignment ? right - sw : left;
        if (tx >= sx && tx < sx + sw &&
            ty >= sy && ty < sy + sh)
            return i;
    }
    return -1;
}

void NotificationPrompt::draw(gfx::Renderer* renderer, bool promptOnly) {
    if (isStale()) return;
    if (!enabled_.load(std::memory_order_acquire)) return;

    std::lock_guard<std::mutex> lg(state_mutex_);
    const u64 now = ult::nowNs();

    for (int i = 0; i < maxNotifications; ++i) {
        const Slot& slot = slots_[i];
        if (!(slot.flags & SLOT_ACTIVE) || slot.data.text.empty() ||
            slot.data.state == PromptState::Inactive) continue;

        float fadeAlpha = 1.0f;
        if (slot.data.state != PromptState::Visible) {
            const float t = std::min(1.0f,
                static_cast<float>((now - slot.data.stateStartNs) / 1'000'000ULL) / FADE_DURATION_MS);
            fadeAlpha = easeInOut(slot.data.state == PromptState::FadingIn ? t : 1.0f - t);
        }

        drawSlot(renderer, slot, static_cast<s32>(slot.yCurrent), fadeAlpha, promptOnly);
    }
}

void NotificationPrompt::update() {
    std::lock_guard<std::mutex> lg(state_mutex_);
    if (isStale()) { clearAll_NoLock(); return; }
    if (ult::launchingOverlay.load(std::memory_order_acquire)) return;

    const u64 now = ult::nowNs();
    bool anyCleared = false;

    for (int i = 0; i < maxNotifications; ++i) {
        Slot& slot = slots_[i];
        if (!(slot.flags & SLOT_ACTIVE)) continue;

        const bool outOfBounds = static_cast<s32>(slot.yTarget) + getEffectiveHeight(slot)
                               > static_cast<s32>(tsl::cfg::FramebufferHeight);
        if (outOfBounds) {
            slot.data.stateStartNs = now;
            if (slot.data.durationMs != 0 && !slot.data.update)
                slot.data.expireNs = now + static_cast<u64>(slot.data.durationMs) * 1'000'000ULL
                                   + FADE_DURATION_MS * 1'000'000ULL;
        } else if (slot.flags & SLOT_SOUND_PENDING) {
            slot.flags &= ~SLOT_SOUND_PENDING;
            triggerNotificationSound.store(true, std::memory_order_release);
            signalSound();
        }

        if (slot.data.iconPending) {
            slot.data.iconPending = false;
            slot.height = 0;   // the icon column may go away: measure again
            slot.linesOk = false;
            const std::string& fname = slot.data.fileName;
            if (!fname.empty()) {
                std::string base = fname;
                const size_t dot  = base.rfind('.');
                if (dot  != std::string::npos) base.erase(dot);
                const size_t dash = base.rfind('-');
                if (dash != std::string::npos) base.erase(dash);
                const std::string iconPath = ult::NOTIFICATIONS_ICONS_PATH + base + ".rgba";
                const s32 dim = iconDim(slot);
                slot.iconBuf = std::make_unique<u8[]>(static_cast<size_t>(dim) * dim * 2);
                // Any square size: a .rgba file has no header, so its side is the square root of
                // its size / 4 (50 x 50: 10000 bytes). 8 to kNotifIconMaxSide px; anything else is
                // not an icon. Fitted to the iconDim box (the layout is the same for every
                // size); the frame draws it as RGBA4444, made as loadRGBA8888toRGBA4444 makes it.
                const size_t dim8888 = static_cast<size_t>(dim) * dim * 4;
                std::unique_ptr<u8[]> file;
                u32 side = 0;
                if (FILE* f = fopen(iconPath.c_str(), "rb")) {
                    long size = -1;
                    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
                    if (size > 0 && fseek(f, 0, SEEK_SET) == 0) {
                        u32 n = 0;
                        while ((n + 1) * (n + 1) * 4u <= static_cast<u32>(size)) ++n;
                        if (n >= kNotifIconMinSide && n <= kNotifIconMaxSide && n * n * 4u == static_cast<u32>(size)) {
                            file.reset(new (std::nothrow) u8[static_cast<size_t>(size)]);
                            if (file && fread(file.get(), 1, static_cast<size_t>(size), f) == static_cast<size_t>(size))
                                side = n;
                        }
                    }
                    fclose(f);
                }
                std::unique_ptr<u8[]> boxed;   // at the box's size
                if (side == static_cast<u32>(dim)) {
                    boxed = std::move(file);
                } else if (side) {
                    boxed.reset(new (std::nothrow) u8[dim8888]);
                    if (boxed)
                        gfx::resizeBitmap(file.get(), side, side, boxed.get(), dim, dim);
                }
                if (boxed) {
                    const u8* s8 = boxed.get();
                    u8* d = slot.iconBuf.get();
                    for (size_t i = 0; i < dim8888; i += 2)
                        *d++ = static_cast<u8>((s8[i] & 0xF0u) | (s8[i + 1] >> 4));
                    slot.flags        |= SLOT_ICON_LOADED;
                    slot.data.hasIcon  = true;
                #ifdef ULTRAHAND_OUNCE_BACKEND
                    // Switch 2: kept at 8 bits for the backend (see uhBackendFrameImage); a larger
                    // file as it is, drawn at the screen's resolution
                    static u32 s_iconKey = 0;
                    slot.icon8888   = std::move(boxed);
                    slot.iconHiSide = (file && side > static_cast<u32>(dim)) ? static_cast<u16>(side) : 0;
                    slot.iconHi     = slot.iconHiSide ? std::move(file) : nullptr;
                    slot.iconKey    = ++s_iconKey ? s_iconKey : ++s_iconKey;   // (never 0)
                #else
                    // Switch 1: kept at 8 bits while the layer is full colour (expanded memory
                    // with glass): put in over the UI as the frame ends (Renderer::addNotifIcon)
                    if (tsl::gfx::Renderer::get().fullColorUi())
                        slot.icon8888 = std::move(boxed);
                #endif
                } else {
                    slot.iconBuf.reset();
                }
            }
        }

        if (slot.flags & SLOT_SLIDING) {
            const float st = std::min(1.0f,
                static_cast<float>((now - slot.slideStartNs) / 1'000'000ULL) / SLIDE_DURATION_MS);
            slot.yCurrent = slot.ySlideFrom + (slot.yTarget - slot.ySlideFrom) * easeInOut(st);
            if (st >= 1.0f) { slot.yCurrent = slot.yTarget; slot.flags &= ~SLOT_SLIDING; }
        }

        const u64 elapsedMs = slot.data.stateStartNs == 0 ? 0
                            : (now - slot.data.stateStartNs) / 1'000'000ULL;
        if (!outOfBounds) switch (slot.data.state) {
            case PromptState::FadingIn:
                if (elapsedMs >= FADE_DURATION_MS) {
                    slot.data.state        = PromptState::Visible;
                    slot.data.stateStartNs = now;
                }
                break;
            case PromptState::Visible:
                if (now >= slot.data.expireNs)
                    startFadeOut(slot.data, now);
                // Live, but its text hasn't changed for its "live_timeout": its writer stopped
                // (a transfer cut off, say). It goes, and its file with it.
                else if (slot.data.update && slot.data.liveTimeoutMs != 0 &&
                         now - slot.data.lastChangeNs >= static_cast<u64>(slot.data.liveTimeoutMs) * 1'000'000ULL)
                    startFadeOut(slot.data, now);
                break;
            case PromptState::FadingOut:
                if (elapsedMs >= FADE_DURATION_MS) {
                    evictSlot_NoLock(i);
                    anyCleared = true;
                }
                break;
            default: break;
        }
    }

    if (anyCleared) repackSlots_NoLock(now);

    while (!pending_queue_.empty()) {
        int freeSlot = -1;
        for (int i = 0; i < maxNotifications; ++i)
            if (!(slots_[i].flags & SLOT_ACTIVE)) { freeSlot = i; break; }
        if (freeSlot < 0) break;
        // top() is const only to protect the ordering; the entry is popped right away
        NotifEntry next = std::move(const_cast<NotifEntry&>(pending_queue_.top()));
        pending_queue_.pop();
        placeInSlot_NoLock(freeSlot, std::move(next), false, false);
    }
}

bool NotificationPrompt::isActive() const {
    if (isStale()) return false;
    std::lock_guard<std::mutex> lg(state_mutex_);
    for (int i = 0; i < maxNotifications; ++i)
        if (slots_[i].flags & SLOT_ACTIVE) return true;
    return !pending_queue_.empty();
}

int NotificationPrompt::activeCount() const {
    if (isStale()) return 0;
    std::lock_guard<std::mutex> lg(state_mutex_);
    int count = 0;
    for (int i = 0; i < maxNotifications; ++i)
        if (slots_[i].flags & SLOT_ACTIVE) ++count;
    return count;
}

void NotificationPrompt::shutdown() {
    enabled_.store(false, std::memory_order_release);
    notificationGeneration.fetch_add(1, std::memory_order_acq_rel);
    generation_.store(notificationGeneration.load(std::memory_order_acquire),
                      std::memory_order_release);
    std::lock_guard<std::mutex> lg(state_mutex_);
    clearAll_NoLock();
}

bool NotificationPrompt::hitTest(s32 tx, s32 ty) const {
    if (isStale()) return false;
    std::lock_guard<std::mutex> lg(state_mutex_);
    return findHitSlot_NoLock(tx, ty) >= 0;
}

bool NotificationPrompt::dismissAt(s32 tx, s32 ty) {
    if (isStale()) return false;
    std::lock_guard<std::mutex> lg(state_mutex_);
    const int idx = findHitSlot_NoLock(tx, ty);
    if (idx < 0) return false;
    Slot& slot = slots_[idx];
    if (slot.data.state != PromptState::FadingOut)
        startFadeOut(slot.data, ult::nowNs());
    return true;
}

bool NotificationPrompt::dismissFront() {
    if (isStale()) return false;
    std::lock_guard<std::mutex> lg(state_mutex_);
    int best  = -1;
    float bestY = 1.0e9f;
    for (int i = 0; i < maxNotifications; ++i) {
        const Slot& slot = slots_[i];
        if (!(slot.flags & SLOT_ACTIVE) || slot.data.state == PromptState::FadingOut) continue;
        if (slot.yCurrent < bestY) { bestY = slot.yCurrent; best = i; }
    }
    if (best < 0) return false;
    startFadeOut(slots_[best].data, ult::nowNs());
    return true;
}

// "scroll" notifications: a wrap width no line reaches, so each line of the text is one line
static constexpr float kNoWrapWidth = 1.0e6f;

// How far a scrolling line is moved left, `ns` after its notification came up: the same motion
// as a focused list item's long label (ListItem::handleScrolling): 2 s at the start, then it
// eases up to 166 px/s (0.5 s), runs, eases to a stop (0.5 s) one loop width along, where the
// copy drawn after it sits where it began, and rests 1 s; over and over. loopW: the line's
// width plus the gap before its copy.
static s32 scrollOffset(u64 ns, s32 loopW) {
    if (loopW <= 0) return 0;
    constexpr double kDelay = 2.0, kPause = 1.0, kMaxV = 166.0, kAccel = 0.5, kDecel = 0.5;
    const double dist      = static_cast<double>(loopW);
    const double accelDist = 0.5 * kMaxV * kAccel;
    const double decelDist = 0.5 * kMaxV * kDecel;
    const double constDist = std::max(0.0, dist - accelDist - decelDist);
    const double constTime = constDist / kMaxV;
    const double scrollDur = kAccel + constTime + kDecel;
    const double t = std::fmod(static_cast<double>(ns) * 1e-9, kDelay + scrollDur + kPause);
    if (t < kDelay) return 0;
    if (t >= kDelay + scrollDur) return 0;   // = loopW: its copy where it began
    const double st = t - kDelay;
    double d;
    if (st <= kAccel) {
        const double u = st / kAccel;
        d = u * u * accelDist;
    } else if (st <= kAccel + constTime) {
        d = accelDist + (st - kAccel) * kMaxV;
    } else {
        const double u = (st - kAccel - constTime) / kDecel;
        d = accelDist + constDist + (1.0 - (1.0 - u) * (1.0 - u)) * (dist - accelDist - constDist);
    }
    return static_cast<s32>(std::min(d, dist));
}

// The gap between a scrolling line and its copy: 8 spaces, as a list item's
static constexpr const char* kScrollGap = "        ";

NotificationPrompt::Lines
NotificationPrompt::getWrappedLines(const std::string& text, float pixelWidth,
                                    size_t fontSize, u8 maxLines,
                                    SplitType splitType) const {
    const std::string& stStr = (splitType == SplitType::Char) ? ult::CHAR_STR
                             : (splitType == SplitType::Auto) ? ult::AUTO_STR
                                                              : ult::WORD_STR;

    Lines split;
    {
        size_t start = 0;
        while (start < text.size() && split.count < maxLines) {
            size_t       pos  = text.find('\n', start);
            const size_t pos2 = text.find("\\n", start);
            if (pos2 != std::string::npos && (pos == std::string::npos || pos2 < pos)) pos = pos2;
            if (pos == std::string::npos) { split.buf[split.count++] = text.substr(start); break; }
            split.buf[split.count++] = text.substr(start, pos - start);
            start = pos + (text[pos] == '\n' ? 1 : 2);
        }
    }

    Lines result;
    for (u8 si = 0; si < split.count && result.count < maxLines; ++si) {
        const auto wrapped = wrapText(split.buf[si], pixelWidth,
                                      stStr, /*useIndent=*/false, s_emptyStr, 0.f, fontSize);
        for (const auto& wl : wrapped) {
            if (result.count >= maxLines) break;
            result.buf[result.count++] = wl;
        }
    }
    if (result.count == 0 && split.count > 0)
        result.buf[result.count++].clear();
    return result;
}

// The height only depends on the slot's text, font size, split type and icon column, so it is
// measured once (wrapping the text is the costly part) and kept until one of those changes.
// Not kept while the fonts aren't loaded yet. Caller holds state_mutex_.
s32 NotificationPrompt::getEffectiveHeight(const Slot& slot) const {
    if (slot.height) return slot.height;
    const s32 h = measureHeight(slot);
    if (tsl::gfx::FontManager::isInitialized()) slot.height = static_cast<s16>(h);
    return h;
}

s32 NotificationPrompt::heightOf(const Slot& slot, s32 lineCount) {
    const s32 height = slotHeight(slot);
    if (lineCount <= 1) return height;
    const auto fm = tsl::gfx::FontManager::getFontMetricsForCharacter('A', slotFont(slot, slot.data.fontSize));
    return height + extraLinesHeight(lineCount - 1, fm.lineHeight);
}

s32 NotificationPrompt::measureHeight(const Slot& slot) const {
    if (slot.data.text.empty()) return slotHeight(slot);

    const IconGeom g            = computeIconGeom(slot);
    const bool     hasTitleLayout = !slot.data.title.empty();

    // Determine wrap width and line cap for the two layout modes
    float wrapW;
    u8    wrapMax;
    if (hasTitleLayout) {
        const s32 taw = g.hasIconCol ? g.textAreaW : (g.boxW - 2 * (g.baseIconPad + 2));
        wrapW   = g.hasIconCol ? static_cast<float>(taw - g.baseIconPad - 2 - NOTIF_WRAP_MARGIN)
                               : static_cast<float>(taw - NOTIF_WRAP_MARGIN);
        wrapMax = 4;
    } else {
        wrapW   = static_cast<float>(g.textAreaW - 4 - NOTIF_WRAP_MARGIN);
        wrapMax = 9;
    }

    // "scroll": one line per line of the text, however wide (drawSlot scrolls the wide ones)
    if (slot.data.scroll) wrapW = kNoWrapWidth;
    const Lines lines = getWrappedLines(stripTextTags(slot.data.text), wrapW,
                                        slotFont(slot, slot.data.fontSize), wrapMax, slot.data.splitType);
    return heightOf(slot, lines.count);
}

void NotificationPrompt::placeInSlot_NoLock(int idx, NotifEntry&& e,
                                             bool isShowNow, bool skipFadeIn,
                                             bool suppressSound) {
    const u64 now = ult::nowNs();

    float ty = 0.f;
    for (int i = 0; i < idx; ++i)
        if (slots_[i].flags & SLOT_ACTIVE) ty += static_cast<float>(getEffectiveHeight(slots_[i]));

    Slot& slot             = slots_[idx];
    slot.data              = std::move(e);
    slot.height            = 0;
    slot.linesOk           = false;
    slot.data.state        = skipFadeIn ? PromptState::Visible : PromptState::FadingIn;
    slot.data.stateStartNs = now;
    slot.data.lastChangeNs = now;   // ("live_timeout" counts from when it is shown)
    slot.data.expireNs     = (slot.data.durationMs == 0 || slot.data.update) ? UINT64_MAX   // live: until its final text
                           : now
                             + (skipFadeIn ? 0ULL : FADE_DURATION_MS * 1'000'000ULL)
                             + slot.data.durationMs * 1'000'000ULL;
    slot.data.hasIcon      = false;
    slot.data.iconPending  = !slot.data.fileName.empty();
    slot.yTarget           = ty;
    slot.yCurrent          = ty;
    slot.iconBuf.reset();
    slot.icon8888.reset();
#ifdef ULTRAHAND_OUNCE_BACKEND
    slot.iconHi.reset();
    slot.iconHiSide = 0;
#endif
    const bool compact = ult::useSwitch2Notifications && ult::useCompactNotifications;
    const bool placedInBounds = (ty + static_cast<float>(compact ? COMPACT_HEIGHT : NOTIF_HEIGHT)
                                 <= static_cast<float>(tsl::cfg::FramebufferHeight));
    slot.flags = SLOT_ACTIVE
               | (compact                            ? SLOT_COMPACT       : 0)
               | (isShowNow                          ? SLOT_SHOW_NOW      : 0)
               | ((slot.data.silent || (suppressSound && placedInBounds)) ? 0 : SLOT_SOUND_PENDING);
}

void NotificationPrompt::repackSlots_NoLock(u64 now) {
    int order[MAX_VISIBLE];
    int count = 0;

    for (int i = 0; i < maxNotifications; ++i)
        if ((slots_[i].flags & SLOT_ACTIVE) && (slots_[i].flags & SLOT_SHOW_NOW)) { order[count++] = i; break; }
    for (int i = 0; i < maxNotifications && count < maxNotifications; ++i)
        if ((slots_[i].flags & SLOT_ACTIVE) && !(slots_[i].flags & SLOT_SHOW_NOW)) order[count++] = i;

    float y = 0.f;
    for (int i = 0; i < count; ++i) {
        Slot& s = slots_[order[i]];
        if (s.yTarget != y || s.yCurrent != y) {
            s.ySlideFrom   = s.yCurrent;
            s.yTarget      = y;
            s.slideStartNs = now;
            s.flags       |= SLOT_SLIDING;
        }
        y += static_cast<float>(getEffectiveHeight(s));
    }

    for (int i = 0; i < count; ++i) {
        if (order[i] == i) continue;
        slots_[i] = std::move(slots_[order[i]]);
    }
    for (int i = count; i < maxNotifications; ++i)
        slots_[i] = Slot{};
}

void NotificationPrompt::applyEllipsis(Lines& lines, u8 maxLines,
                                        float pixelWidth, size_t fontSize,
                                        gfx::Renderer* renderer) const {
    if (maxLines == 0 || lines.count <= maxLines) return;

    std::string overflow = lines.buf[maxLines];
    lines.count = maxLines;

    std::string& last = lines.buf[maxLines - 1];
    last += ' ';
    last += overflow;
    while (!last.empty()) {
        last += "...";
        if (static_cast<float>(renderer->getNotificationTextDimensions(last, false, fontSize).first) <= pixelWidth)
            return;
        last.resize(last.size() - 4);
    }
    last = "...";
}

// t-px outline of a rounded box (the edge of drawRoundedRect's shape), corners anti-aliased
#if !defined(ULTRAHAND_OUNCE_BACKEND)   // (the backend draws it there: see drawSlot)
static void drawRoundedOutline(gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h, s32 r, s32 t, Color color) {
    renderer->drawRect(x + r, y, w - 2 * r, t, color);
    renderer->drawRect(x + r, y + h - t, w - 2 * r, t, color);
    renderer->drawRect(x, y + r, t, h - 2 * r, color);
    renderer->drawRect(x + w - t, y + r, t, h - 2 * r, color);

    // Corner pixel (i, j) of the r x r square: its share of the ring between radius r - t and r
    // around the corner's centre
    const u8 baseA = color.a;
    const float rOut = static_cast<float>(r), rIn = static_cast<float>(r - t);
    for (s32 j = 0; j < r; ++j) {
        for (s32 i = 0; i < r; ++i) {
            const float dx = static_cast<float>(r - i) - 0.5f;
            const float dy = static_cast<float>(r - j) - 0.5f;
            const float d = std::sqrt(dx * dx + dy * dy);
            const float cov = std::min(std::min(d - rIn + 0.5f, rOut - d + 0.5f), 1.0f);
            if (cov <= 0.0f)
                continue;
            color.a = static_cast<u8>(baseA * cov + 0.5f);
            if (!color.a)
                continue;
            renderer->setPixelBlendDst(x + i, y + j, color);
            renderer->setPixelBlendDst(x + w - 1 - i, y + j, color);
            renderer->setPixelBlendDst(x + i, y + h - 1 - j, color);
            renderer->setPixelBlendDst(x + w - 1 - i, y + h - 1 - j, color);
        }
    }
}
#endif

void NotificationPrompt::drawSlot(gfx::Renderer* renderer, const Slot& slot,
                                   s32 baseY, float fadeAlpha, bool promptOnly) {
    // Precompute all faded colours once — avoids applyAlpha+a2 overhead inside loops
    auto fc = [renderer, fadeAlpha](Color c) {
        return renderer->a2(applyAlpha(c, fadeAlpha));
    };
    const Color fadedBgColor    = fc(defaultBackgroundColor);
    const Color fadedTextColor  = fc(notificationTextColor);
    const Color fadedTitleColor = fc(notificationTitleColor);
    const Color fadeTimeColor   = fc(notificationTimeColor);
    const Color fadedEdgeColor  = fc(edgeSeparatorColor);
    const Color fadedBorderColor = fc(notificationBorderColor);
    const Color fadedSeparatorColor = fc(separatorColor);
    const auto drawText = [&](const std::string& text, s32 textX, s32 textY, u32 size, const Color& color) {
        renderer->drawTaggedString(text, textX, textY, size, color, &fadedSeparatorColor, &s_dividerSpecialChars, false, true);
    };

    // ── Layout geometry ──────────────────────────────────────────────────────
    const s32 width     = slotWidth(slot);
    const s32 dim       = iconDim(slot);
    const u8  titleFont = slotFont(slot, TITLE_FONT);
    const s32 x = ult::useRightAlignment
        ? (tsl::cfg::FramebufferWidth - width) : 0;

    const IconGeom g           = computeIconGeom(slot, x);
    const float    innerWf     = static_cast<float>(g.textAreaW - g.baseIconPad - 2);
    const s32  titleTextAreaX  = g.hasIconCol ? g.textAreaX : g.boxX + (g.baseIconPad + 2);
    const s32  titleTextAreaW  = g.hasIconCol ? g.textAreaW : g.boxW - 2 * (g.baseIconPad + 2);
    const float titleInnerWf   = g.hasIconCol ? innerWf : static_cast<float>(titleTextAreaW);
    const u8   fontSize        = slotFont(slot, slot.data.fontSize);
    const Alignment alignment  = slot.data.alignment;
    const bool hasTitleIconLayout = !slot.data.text.empty() && !slot.data.title.empty();

    // ── Line-wrap (single pass shared by height calculation and rendering) ───
    // Lines are wrapped and ellipsised here so effectiveHeight reflects the
    // actual rendered line count, not the pre-ellipsis maximum. Wrapping is the
    // costly part and the text doesn't change while shown, so it is kept in the
    // slot (reset with its height when the text or icon column changes).
    const bool linesKept = slot.linesOk;
    Lines& lines = slot.lines;
    s32   effectiveHeight = slotHeight(slot);

    if (hasTitleIconLayout) {
        // Wrap a small margin short of the timestamp's right edge; the
        // alignment box (titleInnerWf) itself is left untouched.
        const float titleWrapWf = titleInnerWf - NOTIF_WRAP_MARGIN;
        if (!linesKept) {
            const std::string plain = stripTextTags(slot.data.text);
            if (slot.data.scroll) {
                lines = getWrappedLines(plain, kNoWrapWidth, fontSize, 4, slot.data.splitType);
            } else {
                lines = getWrappedLines(plain, titleWrapWf, fontSize, 5, slot.data.splitType);
                applyEllipsis(lines, 4, titleWrapWf, fontSize, renderer);
            }
            carryTextTags(slot.data.text, lines.buf, lines.count);
        }
        effectiveHeight = heightOf(slot, lines.count);
    } else if (!slot.data.text.empty() && g.textAreaW > 0) {
        const float bodyWrapWf = static_cast<float>(g.textAreaW - 4 - NOTIF_WRAP_MARGIN);
        if (!linesKept) {
            const std::string plain = stripTextTags(slot.data.text);
            if (slot.data.scroll) {
                lines = getWrappedLines(plain, kNoWrapWidth, fontSize, 9, slot.data.splitType);
            } else {
                lines = getWrappedLines(plain, bodyWrapWf, fontSize, 9, slot.data.splitType);
                applyEllipsis(lines, 8, bodyWrapWf, fontSize, renderer);
            }
            carryTextTags(slot.data.text, lines.buf, lines.count);
        }
        effectiveHeight = heightOf(slot, lines.count);
    }

    if (!linesKept) slot.linesOk = tsl::gfx::FontManager::isInitialized();

    if (baseY + effectiveHeight > static_cast<s32>(tsl::cfg::FramebufferHeight)) return;

    // The box the notification is drawn in: the whole slot, or (Switch 2 style) inset at the top
    // and sides, where the top inset is the gap to the notification above
    const s32 inset  = g.boxX - x;
    const s32 radius = isCompact(slot) ? COMPACT_RADIUS : S2_RADIUS;
    const s32 boxY   = baseY + inset;
    const s32 boxH   = effectiveHeight - inset;

    // ── Background ───────────────────────────────────────────────────────────
    renderer->enableScissoring(static_cast<u32>(std::max(0, x)),
                               static_cast<u32>(std::max(0, baseY)),
                               static_cast<u32>(width),
                               static_cast<u32>(effectiveHeight));

    if (inset) {
        // (too small for the multi-threaded version to use threads)
        renderer->drawRoundedRectSingleThreaded(g.boxX, boxY, g.boxW, boxH, radius, fadedBgColor);
    } else {
    #if IS_STATUS_MONITOR_DIRECTIVE
        renderer->drawRect(x, baseY, width, effectiveHeight, fadedBgColor);
    #else
        if (!promptOnly && ult::expandedMemory)
            renderer->drawRectMultiThreaded(x, baseY, width, effectiveHeight, fadedBgColor);
        else
            renderer->drawRect(x, baseY, width, effectiveHeight, fadedBgColor);
    #endif
    }

    // ── Icon ─────────────────────────────────────────────────────────────────
    if (g.hasIconCol && slot.data.hasIcon && (slot.flags & SLOT_ICON_LOADED) && slot.iconBuf) {
        const s32 dstX        = g.boxX + g.baseIconPad;
        const s32 iconVertPad = (boxH - dim) / 2 + inset;
        s32 drawH = dim;
        if (dstX + dim > static_cast<s32>(tsl::cfg::FramebufferWidth))
            drawH = 0;
        if (iconVertPad + baseY + drawH > static_cast<s32>(tsl::cfg::FramebufferHeight))
            drawH = static_cast<s32>(tsl::cfg::FramebufferHeight) - iconVertPad - baseY;
        if (drawH > 0) {
            renderer->drawBitmapRGBA4444(
                static_cast<u32>(dstX), static_cast<u32>(iconVertPad + baseY),
                static_cast<u32>(dim), static_cast<u32>(drawH),
                slot.iconBuf.get(), fadeAlpha);
        #ifdef ULTRAHAND_OUNCE_BACKEND
            // Fully shown: its 8 bits on screen (see uhBackendFrameImage). While it fades, the
            // frame's RGBA4444 alone.
            // (Not with HiDPI yet: the backend places it in frame pixels and matches it against
            // the 1x icon, which the 1.5x frame no longer holds; the scaled icon stays.)
            if (slot.icon8888 && fadeAlpha >= 1.0f && !tsl::gfx::Renderer::isHiDPI())
                uhBackendFrameImage(static_cast<int16_t>(dstX), static_cast<int16_t>(iconVertPad + baseY),
                                    static_cast<uint16_t>(dim), static_cast<uint16_t>(dim),
                                    slot.icon8888.get(), slot.iconHi.get(), slot.iconHiSide, slot.iconKey);
        #else
            // Switch 1, full-colour layer: its 8 bits over the UI as the frame ends (fully shown
            // only; while it fades, the UI's RGBA4444 alone)
            if (slot.icon8888 && fadeAlpha >= 1.0f)
                renderer->addNotifIcon(dstX, iconVertPad + baseY, static_cast<u32>(dim),
                                       static_cast<u32>(drawH), slot.icon8888.get());
        #endif
        }
    }

    // ── Text ─────────────────────────────────────────────────────────────────
    if (!slot.data.text.empty() && g.textAreaW > 0) {
        if (hasTitleIconLayout) {
            const auto titleFm   = tsl::gfx::FontManager::getFontMetricsForCharacter('A', titleFont);
            const auto messageFm = tsl::gfx::FontManager::getFontMetricsForCharacter('A', fontSize);
            const s32  innerW    = static_cast<s32>(titleInnerWf);
            const s32  lineCount = static_cast<s32>(lines.count);
            const s32  lineStep  = messageFm.lineHeight + 3;
            static constexpr s32 LINE_GAP = 4;
            // blockH = title row + gap + all message lines with inter-line spacing
            const s32 blockH   = titleFm.lineHeight + LINE_GAP
                               + (lineCount > 0
                                  ? lineCount * messageFm.lineHeight
                                    + (lineCount - 1) * 3
                                  : 0);
            const s32 originY  = (boxH - blockH) / 2 + boxY;
            const s32 titleY   = originY + titleFm.ascent - 3 + 1;
            const s32 messageY = originY + titleFm.lineHeight + LINE_GAP + messageFm.ascent + 1+2;

            drawText(slot.data.title, titleTextAreaX, titleY, titleFont, fadedTitleColor);

            if (slot.data.showTime && slot.data.timestamp[0] != '\0') {
                const s32 tsW = renderer->getNotificationTextDimensions(
                                    slot.data.timestamp, false, titleFont).first;
                const s32 tsRightEdge = g.boxX + g.boxW - g.baseIconPad - 2;
                const s32 tsX = tsRightEdge - tsW;
                if (tsX > titleTextAreaX)
                    renderer->drawNotificationString(slot.data.timestamp, false,
                        tsX, titleY, titleFont, fadeTimeColor);
            }

            // "scroll": cropped at the timestamp's right edge (where it is right-aligned)
            const s32 scrollW = (g.boxX + g.boxW - g.baseIconPad - 2) - titleTextAreaX;
            for (s32 li = 0; li < lineCount; ++li) {
                // "scroll": a line wider than the text area, drawn in it, moving
                if (slot.data.scroll) {
                    const s32 lw = renderer->getTaggedDimensions(lines[li], fontSize, true).first;
                    if (lw > scrollW) {
                        const s32 lineY = messageY + li * lineStep;
                        renderer->enableScissoring(static_cast<u32>(std::max(0, titleTextAreaX)),
                                                   static_cast<u32>(std::max(0, lineY - messageFm.ascent - 2)),
                                                   static_cast<u32>(scrollW),
                                                   static_cast<u32>(messageFm.lineHeight + 6));
                        const s32 loopW = lw + renderer->getNotificationTextDimensions(kScrollGap, false, fontSize).first;
                        const s32 x = titleTextAreaX - scrollOffset(ult::nowNs() - slot.data.arrivalNs, loopW);
                        drawText(lines[li], x, lineY, fontSize, fadedTextColor);
                        if (x + loopW < titleTextAreaX + scrollW)   // its copy, coming in
                            drawText(lines[li], x + loopW, lineY, fontSize, fadedTextColor);
                        renderer->disableScissoring();
                        continue;
                    }
                }
                s32 msgX;
                if (alignment == Alignment::Left) {
                    msgX = titleTextAreaX;
                } else {
                    const s32 lw = renderer->getTaggedDimensions(lines[li], fontSize, true).first;
                    msgX = (alignment == Alignment::Right)
                        ? titleTextAreaX + innerW - lw
                        : titleTextAreaX + (innerW - lw) / 2;
                }
                drawText(lines[li], msgX, messageY + li * lineStep, fontSize, fadedTextColor);
            }

        } else {
            const auto fm        = tsl::gfx::FontManager::getFontMetricsForCharacter('A', fontSize);
            const s32  lineCount = static_cast<s32>(lines.count);
            // total pixel height of the text block including inter-line spacing
            const s32  totalTextH = lineCount > 0
                                  ? lineCount * fm.lineHeight + (lineCount - 1) * 3
                                  : 0;
            const s32  startY    = (boxH - totalTextH) / 2 + fm.ascent + boxY;
            const s32  padAdjust = g.hasIconCol ? g.baseIconPad + 2 : 0;
            const s32  lineStep  = fm.lineHeight + (lineCount > 1 ? 3 : 0);
            const bool needsLineWidth = (alignment != Alignment::Left);

            auto alignedX = [&](s32 contentW) -> s32 {
                if (alignment == Alignment::Left)  return g.textAreaX + 2;
                if (alignment == Alignment::Right) return g.textAreaX + g.textAreaW - contentW - padAdjust - 2;
                return g.textAreaX + (g.textAreaW - contentW - padAdjust) / 2;
            };

            for (s32 li = 0; li < lineCount; ++li) {
                const s32 lineY = startY + li * lineStep;

                const s32 lw = (needsLineWidth || slot.data.scroll)
                    ? renderer->getTaggedDimensions(lines[li], fontSize, true).first
                    : 0;
                const s32 scrollW = g.textAreaW - 4 - NOTIF_WRAP_MARGIN - padAdjust;
                if (slot.data.scroll && lw > scrollW) {
                    // "scroll": drawn in the text area, moving
                    const s32 left = g.textAreaX + 2;
                    renderer->enableScissoring(static_cast<u32>(std::max(0, left)),
                                               static_cast<u32>(std::max(0, lineY - fm.ascent - 2)),
                                               static_cast<u32>(scrollW),
                                               static_cast<u32>(fm.lineHeight + 6));
                    const s32 loopW = lw + renderer->getNotificationTextDimensions(kScrollGap, false, fontSize).first;
                    const s32 x = left - scrollOffset(ult::nowNs() - slot.data.arrivalNs, loopW);
                    drawText(lines[li], x, lineY, fontSize, fadedTextColor);
                    if (x + loopW < left + scrollW)   // its copy, coming in
                        drawText(lines[li], x + loopW, lineY, fontSize, fadedTextColor);
                    renderer->disableScissoring();
                } else {
                    drawText(lines[li], alignedX(lw), lineY, fontSize, fadedTextColor);
                }
            }
        }
    }

    // ── Border ───────────────────────────────────────────────────────────────
    if (inset) {
#if defined(ULTRAHAND_OUNCE_BACKEND)
        // Drawn by the backend at the screen's resolution: a 1 px line drawn here and scaled up
        // 1.5x came out uneven (and the rounded corners' anti-aliasing blotchy)
        if (fadedBorderColor.a) {
            const u32 rgba = u32(fadedBorderColor.r) * 17u | (u32(fadedBorderColor.g) * 17u << 8) |
                             (u32(fadedBorderColor.b) * 17u << 16) | (u32(fadedBorderColor.a) * 17u << 24);
            // In frame pixels: 1.5x the layout's with HiDPI
            const float k = tsl::gfx::Renderer::isHiDPI() ? 1.5f : 1.0f;
            uhBackendFrameOutline(float(g.boxX) * k, float(boxY) * k, float(g.boxW) * k, float(boxH) * k,
                                  float(radius) * k, float(S2_BORDER) * k, rgba);
        }
#else
        drawRoundedOutline(renderer, g.boxX, boxY, g.boxW, boxH, radius, S2_BORDER, fadedBorderColor);
#endif
    } else {
        const s32 edgeX = ult::useRightAlignment ? x : x + width - 1;
        renderer->drawRect(edgeX, baseY, 1, effectiveHeight, fadedEdgeColor);
        renderer->drawRect(x, baseY + effectiveHeight - 1, width, 1, fadedEdgeColor);
    }
    renderer->disableScissoring();
}

namespace elm {

void addInfoTable(List* list, std::initializer_list<InfoField> fields) {
    static constexpr s32 kColumnX  = 120;  // info column
    static constexpr s32 kFontSize = 16;
    static constexpr s32 kStartGap = 20;
    static constexpr s32 kEndGap   = 11;
    static constexpr s32 kLineGap  = 3;
    const float maxWidth = static_cast<float>(cfg::FramebufferWidth - 95 - kColumnX);

    std::vector<std::string> headers, lines;
    for (const InfoField& field : fields) {
        if (field.text.empty())
            continue;
        const auto wrapped = wrapText(field.text, maxWidth, field.wrapMode, false, "", 0, kFontSize);
        for (size_t i = 0; i < wrapped.size(); ++i) {
            headers.push_back(i == 0 ? field.header : std::string());
            lines.push_back(wrapped[i]);
        }
    }
    if (lines.empty())
        return;

    const Color headerColor = sectionTextColor;
    const Color textColor = infoTextColor;
    const u32 height = static_cast<u32>(kFontSize * lines.size() + kLineGap * (lines.size() - 1) + kEndGap);

    list->addItem(new TableDrawer(
        [headers = std::move(headers), lines = std::move(lines), headerColor, textColor]
        (gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) {
            for (size_t i = 0; i < lines.size(); ++i) {
                const s32 rowY = y + kStartGap + static_cast<s32>(i) * (kFontSize + kLineGap);
                renderer->drawStringWithColoredSections(headers[i], false, s_dividerSpecialChars, x + 13, rowY,
                                                        kFontSize, headerColor, textSeparatorColor);
                renderer->drawStringWithColoredSections(lines[i], false, s_dividerSpecialChars, x + kColumnX, rowY,
                                                        kFontSize, textColor, textSeparatorColor);
            }
        },
        false, kEndGap, true), height);
}

} // namespace elm

} // namespace tsl