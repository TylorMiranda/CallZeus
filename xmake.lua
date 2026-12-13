-- CallZeus: adds the "callzeus" console command that brings Zeus (the Warband dog) to the player.
-- One DLL for every flat runtime (1.5.97 through current AE) via Address Library.

set_config("skyrim_vr", false)

includes("lib/commonlibsse-ng")

set_project("CallZeus")
set_version("1.0.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

target("CallZeus")
    add_rules("commonlibsse-ng.plugin", {
        name = "CallZeus",
        author = "Thorium AI",
        description = "Console command callzeus: brings Zeus to the player."
    })

    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
