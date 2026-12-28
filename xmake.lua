-- ZeusMagic: the two spells of the Zeus magic add-on (Thunder Rune, Mending Rune).
-- One DLL for every flat runtime (1.5.97 through current AE) via Address Library.

set_config("skyrim_vr", false)

includes("lib/commonlibsse-ng")

set_project("ZeusMagic")
set_version("1.0.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

target("ZeusMagic")
    add_rules("commonlibsse-ng.plugin", {
        name = "ZeusMagic",
        author = "Thorium AI",
        description = "Zeus's Thunder Rune and Mending Rune."
    })

    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
