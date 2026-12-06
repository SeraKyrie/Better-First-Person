#include "mod/ActionsAndStuffCompatibility.h"

#include "mod/FirstPersonBody.h"

#include <Windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <system_error>

namespace first_person_body {
namespace {

using Json = nlohmann::ordered_json;

constexpr char actionsAndStuffUuid[] = "2cf066eb-1254-4b7d-affb-80fe3216b18c";

struct GeometryAlias {
    char const* alias;
    char const* identifier;
};

struct RenderControllerEntry {
    char const* name;
    char const* condition;
};

std::filesystem::path findResourcePacksDirectory() {
    auto directory = FirstPersonBodyMod::getInstance().getSelf().getModDir().parent_path();
    for (size_t depth = 0; depth < 6 && !directory.empty(); ++depth) {
        std::array candidates{
            directory / "Minecraft Bedrock" / "Users" / "Shared" / "games" / "com.mojang" / "resource_packs",
            directory / "Users" / "Shared" / "games" / "com.mojang" / "resource_packs",
            directory / "resource_packs",
        };
        for (auto const& candidate : candidates) {
            std::error_code error;
            if (std::filesystem::is_directory(candidate, error)) {
                return candidate;
            }
        }

        auto parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = std::move(parent);
    }
    return {};
}

std::string manifestVersion(Json const& manifest) {
    auto const header = manifest.find("header");
    if (header == manifest.end() || !header->is_object()) {
        return "unknown";
    }
    auto const version = header->find("version");
    if (version == header->end()) {
        return "unknown";
    }
    if (version->is_string()) {
        return version->get<std::string>();
    }
    if (!version->is_array()) {
        return "unknown";
    }

    std::string result;
    for (auto const& component : *version) {
        if (!component.is_number_integer()) {
            return "unknown";
        }
        if (!result.empty()) {
            result += '.';
        }
        result += std::to_string(component.get<int>());
    }
    return result.empty() ? "unknown" : result;
}

bool addGeometryAliases(Json& description, bool& changed) {
    auto& geometries = description["geometry"];
    if (geometries.is_null()) {
        geometries = Json::object();
    }
    if (!geometries.is_object()) {
        return false;
    }

    static constexpr std::array aliases{
        GeometryAlias{"layer_3d_wide", "geometry.pandamine5.3d_layer_wide"},
        GeometryAlias{"layer_3d_slim", "geometry.pandamine5.3d_layer_slim"},
        GeometryAlias{"layer_3d_wide_performance", "geometry.pandamine5.performance.3d_layer_wide"},
        GeometryAlias{"layer_3d_slim_performance", "geometry.pandamine5.performance.3d_layer_slim"},
        GeometryAlias{"layer_3d_headless_wide", "geometry.pandamine5.3d_layer_headless_wide"},
        GeometryAlias{"layer_3d_headless_slim", "geometry.pandamine5.3d_layer_headless_slim"},
    };

    for (auto const& alias : aliases) {
        auto const found = geometries.find(alias.alias);
        if (found != geometries.end()) {
            if (!found->is_string() || found->get<std::string>() != alias.identifier) {
                return false;
            }
            continue;
        }
        geometries[alias.alias] = alias.identifier;
        changed = true;
    }
    return true;
}

bool addFirstPersonVariable(Json& description, bool& changed) {
    auto& scripts = description["scripts"];
    if (scripts.is_null()) {
        scripts = Json::object();
    }
    if (!scripts.is_object()) {
        return false;
    }

    auto& variables = scripts["variables"];
    if (variables.is_null()) {
        variables = Json::object();
    }
    if (!variables.is_object()) {
        return false;
    }

    auto const found = variables.find("variable.bfp_first_person");
    if (found != variables.end()) {
        if (!found->is_string() || found->get<std::string>() != "public") {
            return false;
        }
    } else {
        variables["variable.bfp_first_person"] = "public";
        changed = true;
    }

    auto& initialize = scripts["initialize"];
    if (initialize.is_null()) {
        initialize = Json::array();
    }
    if (!initialize.is_array()) {
        return false;
    }
    static constexpr char initializeVariable[] = "v.bfp_first_person = 0.0;";
    if (std::find(initialize.begin(), initialize.end(), initializeVariable) == initialize.end()) {
        initialize.push_back(initializeVariable);
        changed = true;
    }
    return true;
}

bool addRenderControllers(Json& description, bool& changed) {
    auto& renderControllers = description["render_controllers"];
    if (renderControllers.is_null()) {
        renderControllers = Json::array();
    }
    if (!renderControllers.is_array()) {
        return false;
    }

    static constexpr std::array controllers{
        RenderControllerEntry{"controller.render.pandamine5.first_person_layer", "false"},
        RenderControllerEntry{
            "controller.render.pandamine5.third_person_layer",
            "(!q.is_local_player || !variable.bfp_first_person || q.is_in_ui || v.is_paperdoll) "
            "&& !v.map_face_icon && !q.is_spectator",
        },
        RenderControllerEntry{
            "controller.render.bfp.first_person_headless",
            "q.is_local_player && variable.bfp_first_person && !q.is_in_ui && !v.is_paperdoll && !q.is_spectator",
        },
    };

    for (auto const& controller : controllers) {
        bool exists = false;
        for (auto const& entry : renderControllers) {
            if (entry.is_object() && entry.contains(controller.name)) {
                auto const& condition = entry[controller.name];
                if (!condition.is_string() || condition.get<std::string>() != controller.condition) {
                    return false;
                }
                exists = true;
                break;
            }
        }
        if (exists) {
            continue;
        }

        Json entry = Json::object();
        entry[controller.name] = controller.condition;
        renderControllers.push_back(std::move(entry));
        changed = true;
    }
    return true;
}

bool patchPlayerEntityFile(std::filesystem::path const& entityPath, std::string const& version) {
    auto& logger = FirstPersonBodyMod::getInstance().getSelf().getLogger();
    std::ifstream input(entityPath, std::ios::binary);
    if (!input) {
        logger.error("A&S compatibility could not read {}.", entityPath.string());
        return false;
    }

    std::string originalContents{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    if (input.bad()) {
        logger.error("A&S compatibility failed while reading {}.", entityPath.string());
        return false;
    }
    input.close();

    Json entity = Json::parse(originalContents, nullptr, false);
    if (entity.is_discarded() || !entity.is_object()) {
        logger.error("A&S compatibility found invalid JSON in {}.", entityPath.string());
        return false;
    }

    auto clientEntity = entity.find("minecraft:client_entity");
    if (clientEntity == entity.end() || !clientEntity->is_object()) {
        logger.error("A&S compatibility found no minecraft:client_entity in {}.", entityPath.string());
        return false;
    }
    auto description = clientEntity->find("description");
    if (description == clientEntity->end() || !description->is_object()) {
        logger.error("A&S compatibility found no entity description in {}.", entityPath.string());
        return false;
    }
    auto identifier = description->find("identifier");
    if (identifier == description->end() || !identifier->is_string()
        || identifier->get<std::string>() != "minecraft:player") {
        logger.error("A&S compatibility refused to patch unexpected entity {}.", entityPath.string());
        return false;
    }

    bool changed = false;
    if (!addGeometryAliases(*description, changed)
        || !addFirstPersonVariable(*description, changed)
        || !addRenderControllers(*description, changed)) {
        logger.error("A&S compatibility found conflicting player resource fields in {}.", entityPath.string());
        return false;
    }
    if (!changed) {
        logger.info("A&S player compatibility is already present in {}.", entityPath.string());
        return true;
    }

    std::filesystem::path backupPath = entityPath;
    backupPath += ".bfp-original-" + version;
    std::error_code error;
    bool const backupExists = std::filesystem::exists(backupPath, error);
    if (error) {
        logger.error("A&S compatibility could not check backup {}: {}.", backupPath.string(), error.message());
        return false;
    }
    if (!backupExists) {
        std::filesystem::copy_file(entityPath, backupPath, std::filesystem::copy_options::none, error);
        if (error) {
            logger.error("A&S compatibility could not back up {}: {}.", entityPath.string(), error.message());
            return false;
        }
    }

    auto const entityName = entityPath.wstring();
    HANDLE const file = CreateFileW(
        entityName.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr
    );
    if (file == INVALID_HANDLE_VALUE) {
        auto const errorCode = GetLastError();
        logger.error(
            "A&S compatibility could not open {} for in-place writing (Windows error {}).",
            entityPath.string(),
            errorCode
        );
        return false;
    }

    auto writeContents = [file](std::string const& contents, DWORD& errorCode) {
        if (contents.size() > std::numeric_limits<DWORD>::max()) {
            errorCode = ERROR_FILE_TOO_LARGE;
            return false;
        }

        LARGE_INTEGER start{};
        if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) {
            errorCode = GetLastError();
            return false;
        }

        DWORD bytesWritten = 0;
        if (!WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &bytesWritten, nullptr)) {
            errorCode = GetLastError();
            return false;
        }
        if (bytesWritten != contents.size()) {
            errorCode = ERROR_WRITE_FAULT;
            return false;
        }
        if (!SetEndOfFile(file) || !FlushFileBuffers(file)) {
            errorCode = GetLastError();
            return false;
        }
        return true;
    };

    auto const patchedContents = entity.dump();
    DWORD writeError = ERROR_SUCCESS;
    if (!writeContents(patchedContents, writeError)) {
        DWORD restoreError = ERROR_SUCCESS;
        bool const restored = writeContents(originalContents, restoreError);
        CloseHandle(file);
        if (restored) {
            logger.error(
                "A&S compatibility could not write {} (Windows error {}); original contents were restored.",
                entityPath.string(),
                writeError
            );
        } else {
            logger.error(
                "A&S compatibility failed to write {} (Windows error {}) and could not restore it (Windows error {}). "
                "Restore the original from {}.",
                entityPath.string(),
                writeError,
                restoreError,
                backupPath.string()
            );
        }
        return false;
    }
    CloseHandle(file);

    logger.info(
        "Added BFP 3D9 geometry/controller references to A&S {} player data in place. Original saved at {}.",
        version,
        backupPath.string()
    );
    return true;
}

} // namespace

void patchActionsAndStuffPlayerEntity() {
    auto& logger = FirstPersonBodyMod::getInstance().getSelf().getLogger();
    auto const bundledLayerPack =
        FirstPersonBodyMod::getInstance().getSelf().getModDir() / "resource_packs" / "3D9SkinLayer";
    std::error_code error;
    if (!std::filesystem::is_regular_file(bundledLayerPack / "manifest.json", error) || error) {
        logger.warn("A&S compatibility skipped because the bundled 3D9 Skin Layer pack is unavailable.");
        return;
    }

    auto const resourcePacks = findResourcePacksDirectory();
    if (resourcePacks.empty()) {
        logger.warn("A&S compatibility could not locate the instance resource_packs directory.");
        return;
    }

    std::filesystem::directory_iterator iterator(resourcePacks, error);
    if (error) {
        logger.error("A&S compatibility could not scan {}: {}.", resourcePacks.string(), error.message());
        return;
    }

    size_t matches = 0;
    std::filesystem::directory_iterator const end;
    for (; iterator != end; iterator.increment(error)) {
        if (error) {
            logger.error("A&S compatibility stopped scanning {}: {}.", resourcePacks.string(), error.message());
            return;
        }
        auto const& entry = *iterator;
        if (!entry.is_directory(error) || error) {
            error.clear();
            continue;
        }
        auto const manifestPath = entry.path() / "manifest.json";
        std::ifstream manifestInput(manifestPath, std::ios::binary);
        if (!manifestInput) {
            continue;
        }
        Json manifest = Json::parse(manifestInput, nullptr, false);
        if (manifest.is_discarded() || !manifest.is_object()) {
            continue;
        }
        auto header = manifest.find("header");
        if (header == manifest.end() || !header->is_object()) {
            continue;
        }
        auto uuid = header->find("uuid");
        if (uuid == header->end() || !uuid->is_string() || uuid->get<std::string>() != actionsAndStuffUuid) {
            continue;
        }

        ++matches;
        auto const entityPath = entry.path() / "entity" / "dtr.json";
        if (!std::filesystem::is_regular_file(entityPath, error) || error) {
            error.clear();
            logger.error("A&S pack {} has no readable entity\\dtr.json.", entry.path().string());
            continue;
        }
        patchPlayerEntityFile(entityPath, manifestVersion(manifest));
    }

    if (matches == 0) {
        logger.info("A&S compatibility skipped: official A&S pack is not installed in this instance.");
    }
}

} // namespace first_person_body
