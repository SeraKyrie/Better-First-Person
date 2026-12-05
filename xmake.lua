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
    add_rules("@levibuildscript/modpacker", {modVersion = "1.1.1"})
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
        local outputKiwuiTextureDir = path.join(outputResourcePackDir, "textures", "ui", "kiwui")
        local outputKxmTextureDir = path.join(outputResourcePackDir, "textures", "kxm")
        local outputKxmShellDir = path.join(outputKxmTextureDir, "shell")
        local outputKxmIconDir = path.join(outputResourcePackDir, "textures", "kxm", "icons", "ui")
        local legacyResourcePackDir = path.join(outputModDir, "resource_pack")
        if os.isdir(legacyResourcePackDir) then
            os.rm(legacyResourcePackDir)
        end
        if os.isdir(outputResourcePackDir) then
            os.rm(outputResourcePackDir)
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
        if not os.isdir(outputKiwuiTextureDir) then
            os.mkdir(outputKiwuiTextureDir)
        end
        if not os.isdir(outputKxmShellDir) then
            os.mkdir(outputKxmShellDir)
        end
        if not os.isdir(outputKxmIconDir) then
            os.mkdir(outputKxmIconDir)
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
        for _, fileName in ipairs({
            "_ui_defs.json",
            "_global_variables.json",
            "ui_common.json",
            "kxm_menu.json",
            "server_form.json",
            "kxm_modal.json",
            "kiwui.json"
        }) do
            os.cp(path.join(resourcePackDir, "ui", fileName), path.join(outputUiDir, fileName))
        end
        os.cp(
            path.join(resourcePackDir, "textures", "ui", "firstpersonbody_crosshair.png"),
            path.join(outputCrosshairTextureDir, "firstpersonbody_crosshair.png")
        )
        os.cp(
            path.join(resourcePackDir, "textures", "ui", "kiwui", "fill.png"),
            path.join(outputKiwuiTextureDir, "fill.png")
        )
        os.cp(
            path.join(resourcePackDir, "textures", "kxm", "art.png"),
            path.join(outputKxmTextureDir, "art.png")
        )
        os.cp(
            path.join(resourcePackDir, "textures", "kxm", "icons", "ui", "close_x.png"),
            path.join(outputKxmIconDir, "close_x.png")
        )
        for _, fileName in ipairs({
            "chip.png",
            "chip.json",
            "chip_hover.png",
            "chip_hover.json",
            "content.png",
            "content.json",
            "frame.png",
            "frame.json",
            "frame_accent.png",
            "frame_accent.json",
            "header.png",
            "header.json",
            "header_line.png",
            "header_line.json",
            "header_mark.png",
            "header_sep.png",
            "search_field.png",
            "search_field.json",
            "search_field_focus.png",
            "search_field_focus.json"
        }) do
            os.cp(
                path.join(resourcePackDir, "textures", "kxm", "shell", fileName),
                path.join(outputKxmShellDir, fileName)
            )
        end
    end)
