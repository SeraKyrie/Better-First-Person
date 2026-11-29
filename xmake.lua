add_rules("mode.debug", "mode.release")

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")

option("target_type")
    set_default("client")
    set_showmenu(true)
    set_values("client")
option_end()

add_requires("levilamina 26.60.*", {configs = {target_type = get_config("target_type")}})
add_requires("levibuildscript")

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

target("FirstPersonBody")
    add_rules("@levibuildscript/linkrule")
    add_rules("@levibuildscript/modpacker", {modVersion = "1.0.0"})
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE", "_HAS_CXX23=1")
        add_syslinks("user32")
        set_exceptions("none")
        add_cxflags(
            "/EHa",
            "/utf-8",
            "/W4",
            "/w44265",
            "/w44289",
            "/w44296",
            "/w45263",
            "/w44738",
            "/w45204"
        )
        add_cxflags(
            "/EHs",
            "-Wno-microsoft-cast",
            "-Wno-invalid-offsetof",
            "-Wno-c++2b-extensions",
            "-Wno-microsoft-include",
            "-Wno-overloaded-virtual",
            "-Wno-ignored-qualifiers",
            "-Wno-missing-field-initializers",
            "-Wno-potentially-evaluated-expression",
            "-Wno-pragma-system-header-outside-header",
            {tools = {"clang_cl"}}
        )
        set_toolchains("clang-cl")
    end
    add_packages("levilamina")
    set_kind("shared")
    set_languages("c++20")
    set_symbols("debug")
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
    add_includedirs("src")
    after_build(function (target)
        local resourcePackDir = path.join(os.projectdir(), "FirstPersonBody-ResourcePack")
        local outputModDir = path.join(os.projectdir(), "bin", target:name())
        local manifestPath = path.join(outputModDir, "manifest.json")
        local manifestText = assert(io.readfile(manifestPath), "Generated mod manifest is missing.")
        local updatedManifest, replacements =
            manifestText:gsub('"name"%s*:%s*"FirstPersonBody"', '"name": "Better First Person"', 1)
        if replacements == 0 and not updatedManifest:find('"name"%s*:%s*"Better First Person"') then
            raise("Could not set the generated mod name to Better First Person.")
        end
        io.writefile(manifestPath, updatedManifest)
        local writtenManifest = assert(io.readfile(manifestPath), "Could not read the generated mod manifest.")
        if not writtenManifest:find('"name"%s*:%s*"Better First Person"') then
            raise("The generated mod manifest did not retain the Better First Person name.")
        end
        local outputResourcePackDir = path.join(outputModDir, "resource_packs", "FirstPersonBody")
        local outputRenderControllersDir = path.join(outputResourcePackDir, "render_controllers")
        local outputUiDir = path.join(outputResourcePackDir, "ui")
        local outputCrosshairTextureDir = path.join(outputResourcePackDir, "textures", "ui")
        local legacyResourcePackDir = path.join(outputModDir, "resource_pack")
        if os.isdir(legacyResourcePackDir) then
            os.rm(legacyResourcePackDir)
        end
        if not os.isdir(outputResourcePackDir) then
            os.mkdir(outputResourcePackDir)
        end
        if not os.isdir(outputRenderControllersDir) then
            os.mkdir(outputRenderControllersDir)
        end
        if not os.isdir(outputUiDir) then
            os.mkdir(outputUiDir)
        end
        if not os.isdir(outputCrosshairTextureDir) then
            os.mkdir(outputCrosshairTextureDir)
        end
        os.cp(path.join(resourcePackDir, "manifest.json"), path.join(outputResourcePackDir, "manifest.json"))
        for _, fileName in ipairs({
            "firstpersonbody.render_controllers.json",
            "armor.render_controllers.json",
            "armor.leather.render_controllers.json",
            "armor.player.render_controllers.json",
            "armor.v2.render_controllers.json"
        }) do
            os.cp(
                path.join(resourcePackDir, "render_controllers", fileName),
                path.join(outputRenderControllersDir, fileName)
            )
        end
        local obsoleteAnsController =
            path.join(outputRenderControllersDir, "firstpersonbody_ans_compat.render_controllers.json")
        if os.isfile(obsoleteAnsController) then
            os.rm(obsoleteAnsController)
        end
        os.cp(path.join(resourcePackDir, "ui", "hud_screen.json"), path.join(outputUiDir, "hud_screen.json"))
        os.cp(
            path.join(resourcePackDir, "textures", "ui", "firstpersonbody_crosshair.png"),
            path.join(outputCrosshairTextureDir, "firstpersonbody_crosshair.png")
        )
    end)
