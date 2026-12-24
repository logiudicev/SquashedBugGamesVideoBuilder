#include "core/BrandConfig.hpp"
#include "core/SafeFile.hpp"

#include "core/PathText.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace tbr {
namespace {

using Json = nlohmann::json;
namespace fs = std::filesystem;

/// Thrown for a value that is present but unusable; carries the key path.
struct FieldError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string keyName(const char* sectionName, const char* key) {
    std::string name = "\"";
    if (sectionName && *sectionName) name.append(sectionName).append(".");
    return name.append(key).append("\"");
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

const Json* find(const Json& object, const char* key) {
    if (!object.is_object()) return nullptr;
    const auto it = object.find(key);
    return (it == object.end() || it->is_null()) ? nullptr : &*it;
}

const Json* section(const Json& root, const char* key) {
    const Json* value = find(root, key);
    if (value && !value->is_object()) throw FieldError(std::string("\"") + key + "\" must be an object");
    return value;
}

void readString(const Json* object, const char* sectionName, const char* key, std::string& out) {
    const Json* value = object ? find(*object, key) : nullptr;
    if (!value) return;
    if (!value->is_string()) {
        throw FieldError(keyName(sectionName, key) + " must be a string");
    }
    out = value->get<std::string>();
}

/// The program's own folder (with assets/ and config/), for "{app}/..." paths.
fs::path& appFolder() {
    static fs::path folder;
    return folder;
}

constexpr std::string_view kAppPrefix = "{app}/";

fs::path resolvePath(const std::string& text, const fs::path& baseDir) {
    if (text.empty()) return {};
    if (text.starts_with(kAppPrefix) && !appFolder().empty()) {
        return (appFolder() / pathFromUtf8(text.substr(kAppPrefix.size()))).lexically_normal();
    }
    fs::path path = pathFromUtf8(text);
    if (path.is_relative()) path = baseDir / path;
    return path.lexically_normal();
}

void readPath(const Json* object, const char* sectionName, const char* key, const fs::path& baseDir,
              fs::path& out) {
    std::string text;
    readString(object, sectionName, key, text);
    if (!text.empty()) out = resolvePath(text, baseDir);
}

void readColor(const Json* object, const char* key, Color& out) {
    std::string text;
    readString(object, "colors", key, text);
    if (text.empty()) return;
    const auto color = parseHexColor(text);
    if (!color) {
        throw FieldError(std::string("\"colors.") + key + "\" is \"" + text +
                         "\"; expected \"#RRGGBB\" or \"#RRGGBBAA\"");
    }
    out = *color;
}

std::vector<std::string> readStringList(const Json& root, const char* key) {
    std::vector<std::string> out;
    const Json* value = find(root, key);
    if (!value) return out;
    if (!value->is_array()) throw FieldError(std::string("\"") + key + "\" must be a list of strings");
    for (const Json& item : *value) {
        if (!item.is_string()) throw FieldError(std::string("\"") + key + "\" must be a list of strings");
        out.push_back(item.get<std::string>());
    }
    return out;
}

void warnIfMissing(const fs::path& path, const char* what, std::vector<std::string>& warnings) {
    if (path.empty()) {
        warnings.push_back(std::string(what) + " is not set");
        return;
    }
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        warnings.push_back(std::string(what) + " not found: " + pathToUtf8(path));
    }
}

std::string relativeTo(const fs::path& path, const fs::path& baseDir) {
    if (path.empty()) return {};
    if (baseDir.empty()) return pathToUtf8(path);  // kept as it is (absolute in memory)
    std::error_code ec;
    // A file that comes with the program is written as "{app}/...", so the
    // profile keeps finding it when the program is moved or updated.
    if (!appFolder().empty()) {
        const fs::path inApp = fs::relative(path, appFolder(), ec);
        if (!ec && !inApp.empty() && *inApp.begin() != "..") {
            std::string text = pathToUtf8(inApp);
            std::replace(text.begin(), text.end(), '\\', '/');
            return std::string(kAppPrefix) + text;
        }
        ec.clear();
    }
    const fs::path relative = fs::relative(path, baseDir, ec);
    return pathToUtf8(ec || relative.empty() ? path : relative);
}

BrandConfig fromJson(const Json& root, const fs::path& baseDir, std::vector<std::string>& warnings) {
    if (!root.is_object()) throw FieldError("the top level must be a JSON object");

    if (const Json* version = find(root, "schema_version")) {
        if (!version->is_number_integer()) throw FieldError("\"schema_version\" must be a whole number");
        const int found = version->get<int>();
        if (found > BrandConfig::kSchemaVersion) {
            throw FieldError("\"schema_version\" is " + std::to_string(found) +
                             ", newer than this build understands (" +
                             std::to_string(BrandConfig::kSchemaVersion) + "); update the studio");
        }
    } else {
        warnings.emplace_back("\"schema_version\" is missing; assuming 1");
    }

    BrandConfig config;

    const Json* studio = section(root, "studio");
    readString(studio, "studio", "name", config.studioName);
    readPath(studio, "studio", "logo", baseDir, config.studioLogo);

    const Json* game = section(root, "game");
    readString(game, "game", "title", config.gameTitle);
    readString(game, "game", "tagline", config.tagline);
    readPath(game, "game", "logo", baseDir, config.gameLogo);

    if (find(root, "calls_to_action")) {
        config.callsToAction = readStringList(root, "calls_to_action");
        if (config.callsToAction.empty()) throw FieldError("\"calls_to_action\" must not be empty");
    }
    if (const Json* index = find(root, "default_call_to_action")) {
        if (!index->is_number_unsigned() || index->get<std::size_t>() >= config.callsToAction.size()) {
            throw FieldError("\"default_call_to_action\" must be an index into \"calls_to_action\" (0 to " +
                             std::to_string(config.callsToAction.size() - 1) + ")");
        }
        config.defaultCallToAction = index->get<std::size_t>();
    }
    config.featureCallouts = readStringList(root, "feature_callouts");

    if (const Json* badges = find(root, "platform_badges")) {
        if (!badges->is_array()) throw FieldError("\"platform_badges\" must be a list");
        for (const Json& item : *badges) {
            if (!item.is_object()) throw FieldError("each entry of \"platform_badges\" must be an object");
            PlatformBadge badge;
            readString(&item, "platform_badges[]", "id", badge.id);
            readString(&item, "platform_badges[]", "label", badge.label);
            readPath(&item, "platform_badges[]", "image", baseDir, badge.image);
            if (badge.id.empty()) throw FieldError("each entry of \"platform_badges\" needs an \"id\"");
            if (badge.label.empty()) badge.label = badge.id;
            config.platformBadges.push_back(std::move(badge));
        }
    }

    const Json* colors = section(root, "colors");
    readColor(colors, "primary", config.primary);
    readColor(colors, "secondary", config.secondary);
    readColor(colors, "text", config.text);
    readColor(colors, "shadow", config.shadow);

    const Json* fonts = section(root, "fonts");
    readPath(fonts, "fonts", "display", baseDir, config.displayFont);
    readPath(fonts, "fonts", "callout", baseDir, config.calloutFont);
    readPath(fonts, "fonts", "body", baseDir, config.bodyFont);

    std::string lut;
    readString(&root, "", "default_lut", lut);
    config.defaultLut = resolvePath(lut, baseDir);
    if (const Json* strength = find(root, "grade_strength")) {
        if (!strength->is_number() || strength->get<double>() < 0.0 || strength->get<double>() > 2.0) {
            throw FieldError("\"grade_strength\" must be a number from 0 to 2");
        }
        config.gradeStrength = strength->get<double>();
    }

    if (const Json* endCard = section(root, "end_card")) {
        if (const Json* hold = find(*endCard, "hold_seconds")) {
            if (!hold->is_number() || hold->get<double>() < 0.5 || hold->get<double>() > 30.0) {
                throw FieldError("\"end_card.hold_seconds\" must be a number from 0.5 to 30");
            }
            config.endCardHoldSeconds = hold->get<double>();
        }
        readString(endCard, "end_card", "legal_line", config.legalLine);
        readPath(endCard, "end_card", "background", baseDir, config.endCardBackground);
    }
    if (const Json* studioCard = section(root, "studio_card")) readPath(studioCard, "studio_card", "background", baseDir, config.studioCardBackground);
    if (const Json* notice = section(root, "content_notice")) {
        readString(notice, "content_notice", "text", config.noticeText);
        readPath(notice, "content_notice", "image", baseDir, config.noticeImage);
        if (const Json* seconds = find(*notice, "seconds")) {
            if (!seconds->is_number() || seconds->get<double>() < 1.0 || seconds->get<double>() > 10.0) {
                throw FieldError("\"content_notice.seconds\" must be a number from 1 to 10");
            }
            config.noticeSeconds = seconds->get<double>();
        }
    }
    if (const Json* sounds = section(root, "sounds")) {
        for (const auto& [key, list] : {std::pair{"whoosh", &config.whooshSounds}, std::pair{"impact", &config.impactSounds},
                                        std::pair{"riser", &config.riserSounds}}) {
            const Json* files = find(*sounds, key);
            if (!files) continue;
            if (!files->is_array()) throw FieldError(std::string("\"sounds.") + key + "\" must be a list of files");
            for (const Json& file : *files) {
                if (!file.is_string()) throw FieldError(std::string("\"sounds.") + key + "\" must be a list of files");
                if (const fs::path path = resolvePath(file.get<std::string>(), baseDir); !path.empty()) list->push_back(path);
            }
        }
    }
    if (const Json* exported = section(root, "export")) readString(exported, "export", "file_prefix", config.filePrefix);

    warnIfMissing(config.studioLogo, "Studio logo", warnings);
    warnIfMissing(config.gameLogo, "Game logo", warnings);
    warnIfMissing(config.displayFont, "Display font", warnings);
    if (!config.calloutFont.empty()) warnIfMissing(config.calloutFont, "Callout font", warnings);
    warnIfMissing(config.bodyFont, "Body font", warnings);
    if (!config.defaultLut.empty()) warnIfMissing(config.defaultLut, "Default LUT", warnings);
    if (!config.endCardBackground.empty()) warnIfMissing(config.endCardBackground, "End card background", warnings);
    if (!config.studioCardBackground.empty()) warnIfMissing(config.studioCardBackground, "Studio card background", warnings);
    if (!config.noticeImage.empty()) warnIfMissing(config.noticeImage, "Rating picture", warnings);
    for (const auto* list : {&config.whooshSounds, &config.impactSounds, &config.riserSounds}) {
        for (const fs::path& file : *list) warnIfMissing(file, "Stock sound", warnings);
    }
    for (const PlatformBadge& badge : config.platformBadges) {
        if (!badge.image.empty()) {
            warnIfMissing(badge.image, ("Platform badge \"" + badge.id + "\"").c_str(), warnings);
        }
    }
    return config;
}

}  // namespace

std::string exportPrefix(const BrandConfig& config) {
    const auto letter = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'); };
    std::string out;
    for (const char ch : config.filePrefix) {
        if (letter(ch) || ch == '-' || ch == '_') out += ch;
    }
    if (!out.empty()) return out;
    bool atStart = true;
    for (const char ch : config.gameTitle) {
        if (!letter(ch)) {
            atStart = true;
        } else if (atStart) {
            out += ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
            atStart = false;
        }
    }
    return out.empty() ? "video" : out;
}

std::optional<Color> parseHexColor(std::string_view text) {
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#') return std::nullopt;
    std::uint8_t channels[4] = {0, 0, 0, 255};
    for (std::size_t i = 0; i < (text.size() - 1) / 2; ++i) {
        const int hi = hexDigit(text[1 + i * 2]);
        const int lo = hexDigit(text[2 + i * 2]);
        if (hi < 0 || lo < 0) return std::nullopt;
        channels[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return Color{channels[0], channels[1], channels[2], channels[3]};
}

std::string toHexColor(Color color) {
    char buffer[10];
    if (color.a == 255) {
        std::snprintf(buffer, sizeof buffer, "#%02X%02X%02X", color.r, color.g, color.b);
    } else {
        std::snprintf(buffer, sizeof buffer, "#%02X%02X%02X%02X", color.r, color.g, color.b, color.a);
    }
    return buffer;
}

BrandLoadResult parseBrandConfig(std::string_view json, const fs::path& baseDir) {
    BrandLoadResult result;
    try {
        const Json root = Json::parse(json, nullptr, true, /*ignore_comments=*/true);
        result.config = fromJson(root, baseDir, result.warnings);
    } catch (const Json::parse_error& e) {
        result.error = std::string("not valid JSON: ") + e.what();
    } catch (const std::exception& e) {
        result.error = e.what();
    }
    if (!result.config) result.warnings.clear();
    return result;
}

void setBrandAppFolder(const fs::path& folder) { appFolder() = folder.lexically_normal(); }

BrandLoadResult loadBrandConfig(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        BrandLoadResult result;
        result.error = "cannot open " + pathToUtf8(file);
        return result;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    std::error_code ec;
    fs::path baseDir = fs::absolute(file, ec).parent_path();
    if (ec) baseDir = file.parent_path();
    BrandLoadResult result = parseBrandConfig(text.str(), baseDir);
    if (!result.ok()) result.error = pathToUtf8(file) + ": " + result.error;
    return result;
}

namespace {

/// The profile as JSON, with asset paths relative to `baseDir` where possible
/// (or as they are, for an empty `baseDir`).
nlohmann::ordered_json brandToJson(const BrandConfig& config, const fs::path& baseDir) {
    nlohmann::ordered_json root;
    root["schema_version"] = BrandConfig::kSchemaVersion;
    root["studio"] = {{"name", config.studioName}, {"logo", relativeTo(config.studioLogo, baseDir)}};
    root["game"] = {{"title", config.gameTitle},
                    {"tagline", config.tagline},
                    {"logo", relativeTo(config.gameLogo, baseDir)}};
    root["calls_to_action"] = config.callsToAction;
    root["default_call_to_action"] = config.defaultCallToAction;
    root["feature_callouts"] = config.featureCallouts;
    root["platform_badges"] = nlohmann::ordered_json::array();
    for (const PlatformBadge& badge : config.platformBadges) {
        root["platform_badges"].push_back(
            {{"id", badge.id}, {"label", badge.label}, {"image", relativeTo(badge.image, baseDir)}});
    }
    root["colors"] = {{"primary", toHexColor(config.primary)},
                      {"secondary", toHexColor(config.secondary)},
                      {"text", toHexColor(config.text)},
                      {"shadow", toHexColor(config.shadow)}};
    root["fonts"] = {{"display", relativeTo(config.displayFont, baseDir)},
                     {"callout", relativeTo(config.calloutFont, baseDir)},
                     {"body", relativeTo(config.bodyFont, baseDir)}};
    root["default_lut"] = relativeTo(config.defaultLut, baseDir);
    root["grade_strength"] = config.gradeStrength;
    root["end_card"] = {{"hold_seconds", config.endCardHoldSeconds},
                        {"legal_line", config.legalLine},
                        {"background", relativeTo(config.endCardBackground, baseDir)}};
    root["studio_card"] = {{"background", relativeTo(config.studioCardBackground, baseDir)}};
    root["content_notice"] = {{"text", config.noticeText},
                              {"image", relativeTo(config.noticeImage, baseDir)},
                              {"seconds", config.noticeSeconds}};
    {
        Json sounds = Json::object();
        for (const auto& [key, list] : {std::pair{"whoosh", &config.whooshSounds}, std::pair{"impact", &config.impactSounds},
                                        std::pair{"riser", &config.riserSounds}}) {
            Json files = Json::array();
            for (const fs::path& sound : *list) files.push_back(relativeTo(sound, baseDir));
            sounds[key] = std::move(files);
        }
        root["sounds"] = std::move(sounds);
    }
    root["export"] = {{"file_prefix", config.filePrefix}};

    return root;
}

/// The keys of a profile that hold file paths, as JSON pointers; lists of paths end in "/*".
constexpr const char* kPathKeys[] = {"/studio/logo",       "/game/logo",          "/fonts/display",          "/fonts/callout",     "/fonts/body",
                                     "/default_lut",       "/end_card/background", "/studio_card/background", "/content_notice/image",
                                     "/sounds/whoosh/*",   "/sounds/impact/*",    "/sounds/riser/*",         "/platform_badges/*/image"};

/// Calls `change` on every file path in a (partial) profile.
void forEachPath(Json& root, const std::function<void(Json&)>& change) {
    for (const char* key : kPathKeys) {
        const std::string text = key;
        const auto star = text.find("/*");
        if (star == std::string::npos) {
            const Json::json_pointer pointer(text);
            if (root.contains(pointer) && root[pointer].is_string()) change(root[pointer]);
            continue;
        }
        const Json::json_pointer list(text.substr(0, star));
        if (!root.contains(list) || !root[list].is_array()) continue;
        const std::string rest = text.substr(star + 2);  // "" or "/image"
        for (Json& item : root[list]) {
            if (rest.empty()) {
                if (item.is_string()) change(item);
            } else if (item.is_object() && item.contains(rest.substr(1)) && item[rest.substr(1)].is_string()) {
                change(item[rest.substr(1)]);
            }
        }
    }
}

/// The members of `edited` that differ from `base`, recursing into objects.
Json difference(const Json& base, const Json& edited) {
    if (!base.is_object() || !edited.is_object()) return edited;
    Json out = Json::object();
    for (const auto& [key, value] : edited.items()) {
        const auto there = base.find(key);
        if (there == base.end()) {
            out[key] = value;
        } else if (*there != value) {
            out[key] = there->is_object() && value.is_object() ? difference(*there, value) : value;
        }
    }
    return out;
}

}  // namespace

std::optional<std::string> saveBrandConfig(const BrandConfig& config, const fs::path& file) {
    std::error_code ec;
    fs::path baseDir = fs::absolute(file, ec).parent_path();
    if (ec) baseDir = file.parent_path();
    const nlohmann::ordered_json root = brandToJson(config, baseDir);

    // Beside the target and renamed, so a crash never leaves half a file;
    // never throws (Windows briefly locks a file that was just written).
    return replaceFileContents(file, root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + '\n');
}

BrandLoadResult applyBrandOverrides(const BrandConfig& base, std::string_view overrides) {
    if (overrides.empty()) {
        BrandLoadResult same;
        same.config = base;
        return same;
    }
    Json merged = Json::parse(brandToJson(base, {}).dump());
    try {
        const Json patch = Json::parse(overrides);
        if (!patch.is_object()) {
            BrandLoadResult bad;
            bad.error = "the project's brand values must be an object";
            return bad;
        }
        merged.merge_patch(patch);
    } catch (const Json::parse_error& e) {
        BrandLoadResult bad;
        bad.error = std::string("the project's brand values are not valid JSON: ") + e.what();
        return bad;
    }
    BrandLoadResult result = parseBrandConfig(merged.dump(), {});
    if (!result.ok()) result.error = "the project's brand values: " + result.error;
    return result;
}

std::string brandOverridesBetween(const BrandConfig& base, const BrandConfig& edited) {
    const Json a = Json::parse(brandToJson(base, {}).dump()), b = Json::parse(brandToJson(edited, {}).dump());
    const Json diff = difference(a, b);
    return diff.empty() ? std::string{} : diff.dump();
}

std::string brandOverridePaths(std::string_view overrides, const fs::path& baseDir, bool toAbsolute) {
    if (overrides.empty()) return {};
    Json root = Json::parse(overrides);
    forEachPath(root, [&](Json& value) {
        const std::string text = value.get<std::string>();
        if (text.empty()) return;
        value = toAbsolute ? pathToUtf8(resolvePath(text, baseDir)) : relativeTo(pathFromUtf8(text), baseDir);
    });
    return root.dump();
}

std::vector<std::string> brandOverrideNames(std::string_view overrides) {
    std::vector<std::string> names;
    if (overrides.empty()) return names;
    Json root;
    try {
        root = Json::parse(overrides);
    } catch (const Json::parse_error&) {
        return names;
    }
    if (!root.is_object()) return names;
    const auto words = [](std::string text) {
        std::replace(text.begin(), text.end(), '_', ' ');
        return text;
    };
    const auto add = [&](std::string name) {
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(std::move(name));
    };
    // Sections that read as one thing are named once; the others by their keys.
    const std::map<std::string, std::string, std::less<>> whole = {
        {"colors", "colors"}, {"fonts", "fonts"}, {"sounds", "stock sounds"}, {"content_notice", "content notice"},
        {"export", "file names"}, {"end_card", "end card"}, {"studio_card", "studio card background"},
        {"platform_badges", "platform badges"}, {"calls_to_action", "calls to action"}, {"feature_callouts", "feature callouts"},
        {"default_lut", "color grade"}, {"grade_strength", "color grade"}, {"default_call_to_action", "usual call to action"}};
    for (const auto& [section, value] : root.items()) {
        if (const auto found = whole.find(section); found != whole.end()) {
            add(found->second);
        } else if (value.is_object() && !value.empty()) {
            for (const auto& entry : value.items()) {
                const std::string& key = entry.key();
                add(section == "game" && key == "tagline" ? "tagline" : words(section) + " " + words(key));
            }
        } else {
            add(words(section));
        }
    }
    return names;
}

}  // namespace tbr
