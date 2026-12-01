
target("CommonLib")
    add_configfiles("BuildInfo.h.in")
    set_kind("static")
    set_group("common")
    add_includedirs(".", "../", "../../build", {public = true})
    add_headerfiles("**.h")
    add_files("**.cpp")
    add_packages("tiltedcore", "hopscotch-map")

    -- BuildInfo.h is generated at configure time, so BUILD_COMMIT went stale whenever HEAD moved without a
    -- reconfigure (round 0.2 binaries reported v1.8.4-44-g6d791877 from a later commit). Refresh it on every
    -- build; the file is only rewritten when the value changes, so unchanged builds stay incremental.
    before_build(function (target)
        local described = try { function ()
            return (os.iorunv("git", {"describe", "--tags", "--always"}))
        end }
        if not described then
            return
        end
        local tag = described:trim()
        local header = path.join(os.projectdir(), "build", "BuildInfo.h")
        if tag == "" or not os.isfile(header) then
            return
        end
        local text = io.readfile(header)
        local updated = text:gsub('#define BUILD_COMMIT "[^"]*"', function () return '#define BUILD_COMMIT "' .. tag .. '"' end)
        if updated ~= text then
            io.writefile(header, updated)
            cprint("${yellow}refreshed BUILD_COMMIT -> %s", tag)
        end
    end)
