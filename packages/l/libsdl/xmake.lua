package("libsdl")
    set_homepage("https://github.com/devkitPro/SDL")
    set_description("SDL2 for Nintendo Switch using the audout audio backend")
    set_license("Zlib")

    add_deps("mesa", "libnx")

    on_fetch(function(package)
        local package_name = "switch-sdl2-2.28.5-3-any.pkg.tar.zst"
        -- Correct SHA-256 of the audout package (older tree had a typo: a608 vs a692).
        local package_sha256 = "b554bde32201f32f93a5be1a6561cf2abb9fd7755e00ebbce8a692b89cf0646e"
        local vendored = path.join(os.scriptdir(), package_name)
        local package_urls = {
            -- Prefer the vendored copy so CI does not depend on third-party mirrors.
            "file://" .. vendored,
            "https://wii.leseratte10.de/devkitPro/switch/sdl2/" .. package_name,
            "https://web.archive.org/web/2025id_/https://wii.leseratte10.de/devkitPro/switch/sdl2/" .. package_name,
        }
        local root = path.join(os.projectdir(), "build", "sdl2-audout")
        local package_path = path.join(root, package_name)
        local archive = path.join(root, "lib", "libSDL2.a")
        local devkitpro = os.getenv("DEVKITPRO") or "/opt/devkitpro"
        local nm = path.join(devkitpro, "devkitA64", "bin", "aarch64-none-elf-nm")

        local function copy_or_download(url, destination)
            if url:startswith("file://") then
                local src = url:sub(8)
                if not os.isfile(src) then
                    raise("missing vendored SDL2 package: " .. src)
                end
                os.cp(src, destination)
                return
            end
            os.execv("curl", {"-fL", "--retry", "2", "--connect-timeout", "15",
                              url, "-o", destination})
        end

        os.mkdir(root)
        if not os.isfile(package_path) then
            cprint("${color.build.target}downloading${clear} SDL2 audout")
            local downloaded = false
            for _, package_url in ipairs(package_urls) do
                os.tryrm(package_path)
                downloaded = try { function ()
                    copy_or_download(package_url, package_path)
                    if hash.sha256(package_path) ~= package_sha256 then
                        raise("unexpected checksum for " .. package_name .. " from " .. package_url)
                    end
                    return true
                end }
                if downloaded then
                    break
                end
                os.tryrm(package_path)
                cprint("${color.warning}SDL2 audout unavailable from %s", package_url)
            end
            if not downloaded then
                raise("could not obtain " .. package_name)
            end
        elseif hash.sha256(package_path) ~= package_sha256 then
            -- Stale/partial download left behind; refetch.
            os.tryrm(package_path)
            raise("unexpected checksum for cached " .. package_name .. "; delete build/sdl2-audout and retry")
        end
        if not os.isfile(archive) then
            cprint("${color.build.target}extracting${clear} SDL2 audout")
            os.execv("tar", {"--zstd", "-xf", package_path, "--strip-components=4", "-C", root})
        end
        os.execv("sh", {
            "-c",
            'symbols="$($1 -g "$2")" && printf "%s" "$symbols" | grep -q audout && ! printf "%s" "$symbols" | grep -q audren',
            "verify-sdl2-audout",
            nm,
            archive
        })

        return {
            version = "2.28.5-3",
            includedirs = path.join(root, "include"),
            linkdirs = path.join(root, "lib"),
            links = {"SDL2"},
            syslinks = {"pthread"}
        }
    end)
package_end()
