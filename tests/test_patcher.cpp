#include "patcher/ContentQuality.hpp"
#include "patcher/DownloadEta.hpp"
#include "patcher/GDriveUrl.hpp"
#include "patcher/LocalReuse.hpp"
#include "patcher/PatchManifest.hpp"
#include "patcher/PatcherConfig.hpp"
#include "patcher/PlatformId.hpp"

#include "microtest.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>

using namespace uaro;

TEST_CASE(manifest_parse_basic) {
    const std::string txt =
        "# comment\n"
        "// also comment\n"
        "\n"
        "platforms/win-x64/uaro_client.exe abcdef0123 https://drive/uc?id=1\n"
        "root/data.grf 99AABB https://drive/uc?id=2\n"
        "root/BGM/1.mp3 cafe\n";  // mirror optional
    auto e = PatchManifest::parse(txt);
    CHECK(e.size() == 3);

    CHECK(e[0].platform == "win-x64");
    CHECK(e[0].dest == "uaro_client.exe");
    CHECK(e[0].sha512 == "abcdef0123");
    CHECK(e[0].mirror == "https://drive/uc?id=1");

    CHECK(e[1].platform == "");          // root/ = any platform
    CHECK(e[1].dest == "data.grf");
    CHECK(e[1].sha512 == "99aabb");      // lowercased

    CHECK(e[2].dest == "BGM/1.mp3");
    CHECK(e[2].mirror == "");            // no mirror field
}

TEST_CASE(manifest_skips_malformed) {
    const std::string txt =
        "garbage/path/x sha url\n"   // unknown prefix -> skipped
        "root/onlyonefield\n"        // < 2 fields -> skipped
        "root/ok deadbeef url\n";
    auto e = PatchManifest::parse(txt);
    CHECK(e.size() == 1);
    CHECK(e[0].dest == "ok");
}

TEST_CASE(manifest_for_platform_filters) {
    const std::string txt =
        "platforms/win-x64/a.exe h1 u1\n"
        "platforms/ubuntu-x64/a h2 u2\n"
        "root/shared h3 u3\n";
    auto all = PatchManifest::parse(txt);

    auto win = PatchManifest::forPlatform(all, "win-x64");
    CHECK(win.size() == 2);  // win-x64 + root
    CHECK(win[0].platform == "win-x64");
    CHECK(win[1].platform == "");

    auto unknown = PatchManifest::forPlatform(all, "");  // unknown OS -> root only
    CHECK(unknown.size() == 1);
    CHECK(unknown[0].dest == "shared");
}

TEST_CASE(gdrive_url_id) {
    CHECK(gdriveFileId("https://drive.google.com/uc?export=download&id=18t4sQjNBOWPONZ") ==
          "18t4sQjNBOWPONZ");
    CHECK(gdriveFileId("https://drive.google.com/file/d/1z4yNmI1EQZA6n/view?usp=sharing") ==
          "1z4yNmI1EQZA6n");
    CHECK(gdriveFileId("https://drive.usercontent.google.com/download?id=ABC-_123&export=download") ==
          "ABC-_123");
    CHECK(gdriveFileId("https://drive.google.com/open?id=XyZ9") == "XyZ9");
    CHECK(gdriveFileId("https://example.com/no-id-here") == "");
    CHECK(gdriveDirectUrl("ABC123") ==
          "https://drive.usercontent.google.com/download?id=ABC123&export=download&confirm=t");
    CHECK(gdriveDirectUrl("") == "");
}

TEST_CASE(patcher_cfg_parse) {
    auto cfg = PatcherConfig::parse(
        "# comment\n"
        "  http://a/downloads.list  \n"
        "\n"
        "https://b/downloads.list\n");
    CHECK(cfg.manifestUrls.size() == 2);
    CHECK(cfg.manifestUrls[0] == "http://a/downloads.list");
    CHECK(cfg.manifestUrls[1] == "https://b/downloads.list");

    auto def = PatcherConfig::defaults();
    CHECK(def.manifestUrls.size() == 4);  // GDrive primary + http + https patcher.bornrok.com + patcher.uaro.kiev.ua
    CHECK(def.manifestUrls.back() == "https://patcher.uaro.kiev.ua/downloads.list");
    // Round-trip: serialize -> parse keeps the URLs.
    CHECK(PatcherConfig::parse(def.serialize()).manifestUrls == def.manifestUrls);
}

// A patcher.cfg written by an older client gets the new mirror; a list the player edited is left alone.
TEST_CASE(patcher_cfg_old_defaults_upgraded) {
    PatcherConfig old{{"https://drive.google.com/open?id=16DbJROqte1a-gHnJ9y3hlBztLGbtMfWi",
                       "http://patcher.bornrok.com/downloads.list", "https://patcher.bornrok.com/downloads.list"}};
    CHECK(old.upgradeOldDefaults());
    CHECK(old.manifestUrls == PatcherConfig::defaults().manifestUrls);
    CHECK(!old.upgradeOldDefaults());
    PatcherConfig own{{"https://my.host/downloads.list"}};
    CHECK(!own.upgradeOldDefaults());
    CHECK(own.manifestUrls.size() == 1);
}

// The servers asked for a file: the one the list came from first, then every other one; https instead of http.
TEST_CASE(patcher_cfg_file_servers) {
    const auto def = PatcherConfig::defaults();
    const std::string b = "https://patcher.bornrok.com/downloads.list", u = "https://patcher.uaro.kiev.ua/downloads.list";
    CHECK((def.fileServers(def.manifestUrls[0]) == std::vector<std::string>{b, u}));  // the list came from Drive
    CHECK((def.fileServers(u) == std::vector<std::string>{u, b}));
    CHECK((def.fileServers("http://patcher.bornrok.com/downloads.list") ==
           std::vector<std::string>{"http://patcher.bornrok.com/downloads.list", b, u}));
    PatcherConfig http{{"http://a/downloads.list"}};
    CHECK((http.fileServers("http://a/downloads.list") == std::vector<std::string>{"http://a/downloads.list"}));
}

TEST_CASE(manifest_server_fallback_url) {
    CHECK(serverFileUrl("http://patcher.bornrok.com/downloads.list", "root/data.grf") ==
          "http://patcher.bornrok.com/root/data.grf");
    CHECK(serverFileUrl("https://host/sub/downloads.list", "platforms/win-x64/uaro_client.exe") ==
          "https://host/sub/platforms/win-x64/uaro_client.exe");
}

TEST_CASE(content_quality_defaults) {
    // 4k tier.
    CHECK(defaultQuality("windows-x64") == "4k");
    CHECK(defaultQuality("linux-x64") == "4k");
    CHECK(defaultQuality("macos-x64") == "4k");
    CHECK(defaultQuality("macos-arm") == "4k");
    CHECK(defaultQuality("xbox") == "4k");
    CHECK(defaultQuality("ps5") == "4k");
    // 1k tier (incl. the former 2k platforms and steamdeck/switch/mobile).
    CHECK(defaultQuality("windows-arm") == "1k");
    CHECK(defaultQuality("linux-arm") == "1k");
    CHECK(defaultQuality("android-x64") == "1k");
    CHECK(defaultQuality("android-arm") == "1k");
    CHECK(defaultQuality("steamdeck") == "1k");
    CHECK(defaultQuality("switch") == "1k");
    CHECK(defaultQuality("iphone") == "1k");
    CHECK(defaultQuality("") == "1k");        // unknown -> 1k
}

TEST_CASE(content_quality_bundled) {
    CHECK(isBundledPlatform("xbox"));
    CHECK(isBundledPlatform("ps4"));
    CHECK(isBundledPlatform("ps5"));
    CHECK(isBundledPlatform("switch"));
    CHECK(!isBundledPlatform("iphone"));       // iOS DOES download content (root + 4k/2k/1k) — S. 2026-07-24
    CHECK(!isBundledPlatform("ipad"));
    CHECK(!isBundledPlatform("android-arm"));  // Android DOES download content
    CHECK(!isBundledPlatform("android-x64"));
    CHECK(!isBundledPlatform("windows-x64"));
    CHECK(!isBundledPlatform("steamdeck"));   // Deck is NOT bundled (downloads content)
    CHECK(!isBundledPlatform("macos-arm"));   // desktop mac downloads content (not a store bundle)
    CHECK(!isBundledPlatform(""));
}

TEST_CASE(content_quality_resolve) {
    CHECK(resolveQuality("4k", "linux-arm") == "4k");  // explicit config wins over the 1k default
    CHECK(resolveQuality("1k", "windows-x64") == "1k");
    CHECK(resolveQuality("", "windows-x64") == "4k");  // empty -> platform default
    CHECK(resolveQuality("2k", "windows-x64") == "1k");  // no 2k textures any more -> 1k
    CHECK(resolveQuality("2k", "windows-x64", true) == "2k");  // sprites: 1k or 2k
    CHECK(resolveQuality("4k", "windows-x64", true) == "2k");  // no 4k sprites -> 2k
    CHECK(resolveQuality("garbage", "switch") == "1k");
}

TEST_CASE(manifest_quality_and_events_categories) {
    const std::string txt =
        "4k/texture.zip aa mirror4t\n"
        "4k/sprite.zip bb mirror4s\n"
        "1k/texture.zip cc mirror1t\n"
        "1k/sprite.zip dd mirror1s\n"
        "events/addons.zip ee mirrorE\n"
        "root/data.zip ff mirrorR\n"
        "platforms/win-x64/UaRO.exe 11 mirrorW\n";
    auto all = PatchManifest::parse(txt);
    CHECK(all.size() == 7);
    // Quality entries: dest drops the quality dir, kind derived from the name.
    CHECK(all[0].category == PatchCat::Quality);
    CHECK(all[0].quality == "4k");
    CHECK(all[0].kind == "texture");
    CHECK(all[0].dest == "texture.zip");   // 1k & 4k share this local file
    CHECK(all[1].kind == "sprite");
    CHECK(all[4].category == PatchCat::Events);
    CHECK(all[4].dest == "events/addons.zip");
    CHECK(all[5].category == PatchCat::Root);
    CHECK(all[6].category == PatchCat::Platform);
}

TEST_CASE(manifest_select_desktop_mixed_quality) {
    const std::string txt =
        "4k/texture.zip aa m\n4k/sprite.zip bb m\n1k/texture.zip cc m\n1k/sprite.zip dd m\n"
        "events/addons.zip ee m\nevents/uaro.zip ef m\n"
        "root/data.zip ff m\nplatforms/win-x64/UaRO.exe 11 m\nplatforms/linux-x64/UaRO 22 m\n";
    auto all = PatchManifest::parse(txt);
    // Desktop win-x64, 4k texture + 1k sprite (sprites not ready in 4k yet).
    ContentSelection sel{"win-x64", false, false, "4k", "1k"};
    auto got = PatchManifest::selectForContent(all, sel);
    // root + win-x64 platform + 2 events + 4k texture + 1k sprite + 1k texture as texture.orig (no orig/ line)
    // + 1k sprite as the dye guide (always, S. 19.12) = 8; linux binary + the 4k sprite pack excluded.
    CHECK(got.size() == 8);
    int tex = 0, spr = 0, evt = 0, plat = 0, root = 0;
    for (auto& e : got) {
        if (e.kind == "texture") { ++tex; CHECK(e.quality == "4k"); }
        if (e.kind == "sprite") { ++spr; CHECK(e.quality == "1k"); }
        if (e.category == PatchCat::Events) ++evt;
        if (e.category == PatchCat::Platform) { ++plat; CHECK(e.platform == "win-x64"); }
        if (e.category == PatchCat::Root) ++root;
    }
    CHECK(tex == 1); CHECK(spr == 1); CHECK(evt == 2); CHECK(plat == 1); CHECK(root == 1);
}

TEST_CASE(manifest_select_bundled_events_only) {
    const std::string txt =
        "4k/texture.zip aa m\n4k/sprite.zip bb m\n1k/texture.zip cc m\n1k/sprite.zip dd m\n"
        "events/addons.zip ee m\nevents/uaro.zip ef m\n"
        "root/data.zip ff m\nplatforms/xbox-x64/pkg.zip 11 m\n";
    auto all = PatchManifest::parse(txt);
    // A bundled console (base content baked, quality irrelevant) -> ONLY the two event packs.
    ContentSelection sel{"", true, false, "4k", "4k"};
    auto got = PatchManifest::selectForContent(all, sel);
    CHECK(got.size() == 2);
    for (auto& e : got) CHECK(e.category == PatchCat::Events);
}

TEST_CASE(manifest_select_mobile_skips_platform_keeps_content) {
    // iOS/Android: the binary ships in the store package -> skip platforms/, but STILL download
    // root/ + the chosen quality packs + events (S. 2026-07-24).
    const std::string txt =
        "4k/texture.zip aa m\n1k/texture.zip cc m\n1k/sprite.zip dd m\n"
        "events/addons.zip ee m\n"
        "root/data.zip ff m\nplatforms/android-arm/libmain.so 11 m\n";
    auto all = PatchManifest::parse(txt);
    ContentSelection sel{"android-arm", /*bundled*/ false, /*skipPlatformBinary*/ true, "1k", "1k"};
    auto got = PatchManifest::selectForContent(all, sel);
    // root + 1k texture + 1k sprite + 1 event + the same 1k packs as texture.orig / the dye guide (S. 19.12: 1k
    // always lands there; texture.zip / sprite.zip are then taken from them) = 6; no android platform binary.
    CHECK(got.size() == 6);
    int plat = 0, root = 0, evt = 0, q = 0;
    for (auto& e : got) {
        if (e.category == PatchCat::Platform) ++plat;
        if (e.category == PatchCat::Root) ++root;
        if (e.category == PatchCat::Events) ++evt;
        if (e.category == PatchCat::Quality) { ++q; CHECK(e.quality == "1k" || e.quality == "orig"); }
    }
    CHECK(plat == 0); CHECK(root == 1); CHECK(evt == 1); CHECK(q == 4);
}

TEST_CASE(content_quality_mobile_store) {
    CHECK(isMobileStorePlatform("iphone"));
    CHECK(isMobileStorePlatform("ipad"));
    CHECK(isMobileStorePlatform("android-arm"));
    CHECK(isMobileStorePlatform("android-x64"));
    CHECK(!isMobileStorePlatform("windows-x64"));
    CHECK(!isMobileStorePlatform("macos-arm"));
    CHECK(!isMobileStorePlatform("xbox"));   // console = bundled, not the mobile-store category
    CHECK(!isMobileStorePlatform(""));
}

TEST_CASE(platform_osrelease_parse) {
    CHECK(linuxDistroFromOsRelease("NAME=\"Ubuntu\"\nID=ubuntu\nVERSION_ID=\"24.04\"\n") == "ubuntu");
    CHECK(linuxDistroFromOsRelease("ID=debian\n") == "debian");
    CHECK(linuxDistroFromOsRelease("ID='fedora'\n") == "fedora");
    CHECK(linuxDistroFromOsRelease("ID=steamos\nID_LIKE=arch\n") == "steamos");
    // Unknown distro but a known parent in ID_LIKE.
    CHECK(linuxDistroFromOsRelease("ID=linuxmint\nID_LIKE=\"ubuntu debian\"\n") == "ubuntu");
    // Truly unknown -> empty.
    CHECK(linuxDistroFromOsRelease("ID=arch\n") == "");
}

// ---- the pack of original textures (orig/ -> texture.orig): alpha for the packs' opaque effect .webp ----

TEST_CASE(manifest_orig_textures_above_1k) {
    const std::string txt = "orig/texture_orig.zip ee mo\n4k/texture.zip aa m\n1k/texture.zip cc m\n";
    auto all = PatchManifest::parse(txt);
    for (const char* q : {"1k", "4k"}) {  // texture.orig at every quality (S. 19.12)
        ContentSelection sel{"win-x64", false, false, q, "1k"};
        int orig = 0;
        for (auto& e : PatchManifest::selectForContent(all, sel))
            if (e.dest == kOrigTexturesDest) {
                ++orig;
                CHECK(e.kind == "texture-orig");
                CHECK(e.sha512 == "ee");
                CHECK(e.serverPath == "orig/texture_orig.zip");
            }
        CHECK(orig == 1);
    }
    ContentSelection sb{"", true, false, "1k", "1k"};  // bundled: events only
    for (auto& e : PatchManifest::selectForContent(all, sb)) CHECK(e.dest != kOrigTexturesDest);
}

// No orig/ line in downloads.list (the live manifest 18.12 has only 1k/texture.zip): the 1k texture pack IS
// the originals, so a 4k client takes it as texture.orig. S. 18.12: "патчер не докачал пакет текстур 1к".
TEST_CASE(manifest_orig_falls_back_to_1k_textures) {
    const std::string txt = "4k/texture.zip aa m\n1k/texture.zip cc m1\n1k/sprite.zip ss m\n";
    auto all = PatchManifest::parse(txt);
    ContentSelection sel{"win-x64", false, false, "4k", "1k"};
    int orig = 0, tex = 0;
    for (auto& e : PatchManifest::selectForContent(all, sel)) {
        if (e.dest == kOrigTexturesDest) {
            ++orig;
            CHECK(e.kind == "texture-orig");
            CHECK(e.sha512 == "cc");
            CHECK(e.serverPath == "1k/texture.zip");
        } else if (e.kind == "texture") {
            ++tex;
            CHECK(e.sha512 == "aa");
        }
    }
    CHECK(orig == 1);
    CHECK(tex == 1);
    {  // texture.orig before texture.zip, so a local 1k texture.zip is adopted before 4k overwrites it
        auto got = PatchManifest::selectForContent(all, sel);
        int io = -1, it = -1;
        for (int i = 0; i < static_cast<int>(got.size()); ++i) {
            if (got[i].dest == kOrigTexturesDest) io = i;
            else if (got[i].kind == "texture") it = i;
        }
        CHECK(io >= 0 && it > io);
    }
    {  // 1k too (S. 19.12 «текстуры 1к -- в texture.orig»): texture.orig first, texture.zip (same sha) after it
        ContentSelection s1{"win-x64", false, false, "1k", "1k"};
        auto got = PatchManifest::selectForContent(all, s1);
        int io = -1, it = -1;
        for (int i = 0; i < static_cast<int>(got.size()); ++i) {
            if (got[i].dest == kOrigTexturesDest) io = i;
            else if (got[i].kind == "texture") it = i;
        }
        CHECK(io >= 0 && it > io);
        CHECK(got[io].sha512 == got[it].sha512);
    }
    ContentSelection sb{"", true, false, "4k", "1k"};
    for (auto& e : PatchManifest::selectForContent(all, sb)) CHECK(e.dest != kOrigTexturesDest);
}

// ---- 2k/4k sprite packs: the 1k pack as the dye guide (sprite_1k.dyeguide) -------------------------------
// WebP frames have no palette indices; the client recovers them from the 1k .spr bodies/heads, so a client
// on 2k/4k sprites also keeps the 1k pack -- under its own name (the quality packs share "sprite.zip").

TEST_CASE(manifest_select_2k_sprite_adds_1k_dyeguide_first) {
    const std::string txt = "2k/sprite.zip bb m2\n1k/sprite.zip dd m1\n1k/texture.zip cc m\nroot/data.zip ff m\n";
    auto all = PatchManifest::parse(txt);
    ContentSelection sel{"win-x64", false, false, "1k", "2k"};
    auto got = PatchManifest::selectForContent(all, sel);
    int guide = -1, spr = -1;
    for (int i = 0; i < static_cast<int>(got.size()); ++i) {
        if (got[i].dest == kDyeGuideDest) guide = i;
        if (got[i].kind == "sprite") spr = i;
    }
    CHECK(guide >= 0);
    CHECK(spr >= 0);
    CHECK(guide < spr);  // processed first: it can take over the local 1k sprite.zip before 2k replaces it
    CHECK(got[guide].sha512 == "dd");
    CHECK(got[guide].mirror == "m1");
    CHECK(got[guide].serverPath == "1k/sprite.zip");
    CHECK(got[guide].kind == "sprite-dyeguide");
    CHECK(got[spr].quality == "2k");
    CHECK(got.size() == 5);  // data + 1k texture + its texture.orig (S. 19.12) + 2k sprite + guide
}

TEST_CASE(manifest_select_dyeguide_always) {
    // S. 19.12 «спрайты 1к должны качаться в файл sprite_1k.dyeguide»: the 1k pack is the guide at every quality,
    // before the sprite pack (at 1k sprite.zip has the same sha512 and is taken from it).
    const std::string txt = "2k/sprite.zip bb m\n1k/sprite.zip dd m\n4k/sprite.zip dd m\n";
    auto all = PatchManifest::parse(txt);
    for (const char* q : {"1k", "2k", "4k"}) {
        ContentSelection sq{"win-x64", false, false, "1k", q};
        auto got = PatchManifest::selectForContent(all, sq);
        int guide = -1, spr = -1;
        for (int i = 0; i < static_cast<int>(got.size()); ++i) {
            if (got[i].dest == kDyeGuideDest) guide = i;
            else if (got[i].kind == "sprite") spr = i;
        }
        CHECK(guide >= 0 && spr > guide);
        CHECK(got[guide].sha512 == "dd");
    }
    // A manifest without a 1k sprite row -> nothing to guide with.
    auto only2k = PatchManifest::parse("2k/sprite.zip bb m\n");
    ContentSelection s2{"win-x64", false, false, "1k", "2k"};
    for (auto& e : PatchManifest::selectForContent(only2k, s2)) CHECK(e.dest != kDyeGuideDest);
    // Bundled consoles download events only.
    ContentSelection sb{"", true, false, "1k", "2k"};
    for (auto& e : PatchManifest::selectForContent(all, sb)) CHECK(e.dest != kDyeGuideDest);
}

namespace {
std::string tmpDir(const char* name) {
    namespace sfs = std::filesystem;
    const sfs::path d = sfs::temp_directory_path() / (std::string("uaro_reuse_") + name);
    std::error_code ec;
    sfs::remove_all(d, ec);
    sfs::create_directories(d, ec);
    return d.string();
}
void writeText(const std::string& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
std::string readText(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
}  // namespace

TEST_CASE(local_reuse_1k_to_2k_keeps_the_1k_pack_as_the_guide) {
    // 1k -> 2k: sprite.zip holds the 1k pack (its verify record says sha "dd"). The guide row wants "dd" ->
    // adopted from sprite.zip without a download; sprite.zip stays in place until 2k replaces it.
    const std::string d = tmpDir("a");
    writeText(d + "/sprite.zip", "ONE-K-PACK");
    LocalFileMap cache;
    u64 sz = 0; i64 mt = 0;
    CHECK(localFileStat(d + "/sprite.zip", sz, mt));
    cache["sprite.zip"] = LocalFileRec{sz, mt, "dd"};
    int hashed = 0;
    auto hasher = [&](const std::string&) -> std::optional<std::string> { ++hashed; return std::nullopt; };
    const std::string src = findLocalCopy(d, kDyeGuideDest, "dd", cache, hasher);
    CHECK(src == d + "/sprite.zip");
    CHECK(hashed == 0);  // the verify record was enough
    CHECK(adoptLocalCopy(src, d + "/" + kDyeGuideDest));
    CHECK(readText(d + "/" + kDyeGuideDest) == "ONE-K-PACK");
    CHECK(readText(d + "/sprite.zip") == "ONE-K-PACK");  // the 1k pack still mounted if 2k fails to download
}

TEST_CASE(local_reuse_2k_to_1k_takes_the_guide_back) {
    // 2k -> 1k: sprite.zip holds 2k ("bb"), the guide holds 1k ("dd"). The 1k sprite row wants "dd" at
    // sprite.zip -> the guide replaces it, no download.
    const std::string d = tmpDir("b");
    writeText(d + "/sprite.zip", "TWO-K-PACK");
    writeText(d + "/" + kDyeGuideDest, "ONE-K-PACK");
    LocalFileMap cache;
    u64 sz = 0; i64 mt = 0;
    CHECK(localFileStat(d + "/sprite.zip", sz, mt));
    cache["sprite.zip"] = LocalFileRec{sz, mt, "bb"};
    CHECK(localFileStat(d + "/" + kDyeGuideDest, sz, mt));
    cache[kDyeGuideDest] = LocalFileRec{sz, mt, "dd"};
    auto hasher = [&](const std::string&) -> std::optional<std::string> { return std::nullopt; };
    const std::string src = findLocalCopy(d, "sprite.zip", "dd", cache, hasher);
    CHECK(src == d + "/" + kDyeGuideDest);
    CHECK(adoptLocalCopy(src, d + "/sprite.zip"));
    CHECK(readText(d + "/sprite.zip") == "ONE-K-PACK");
}

TEST_CASE(local_reuse_ignores_stale_records_and_hashes_known_names) {
    const std::string d = tmpDir("c");
    writeText(d + "/sprite.zip", "CHANGED");
    LocalFileMap cache;
    cache["sprite.zip"] = LocalFileRec{3, 1, "dd"};  // size/mtime no longer match -> not trusted
    std::vector<std::string> asked;
    auto hasher = [&](const std::string& p) -> std::optional<std::string> {
        asked.push_back(p);
        return std::string("zz");
    };
    CHECK(findLocalCopy(d, kDyeGuideDest, "dd", cache, hasher).empty());
    CHECK(asked.size() == 1);  // the stale file was hashed once, and did not match
    // With a matching hash it is found.
    auto good = [&](const std::string&) -> std::optional<std::string> { return std::string("dd"); };
    CHECK(findLocalCopy(d, kDyeGuideDest, "dd", cache, good) == d + "/sprite.zip");
    // The destination itself is never a source.
    CHECK(findLocalCopy(d, "sprite.zip", "dd", cache, good).empty());
}

// S. 18.12: the patcher shows the download speed and the time left of the current file.
TEST_CASE(download_eta_needs_a_measured_rate) {
    DownloadEta eta;
    eta.sample("sprite.zip", 0, 0.0);
    CHECK(eta.label(0, 100u << 20).empty());  // nothing measured yet
}

TEST_CASE(download_eta_speed_and_time_left) {
    DownloadEta eta;
    eta.sample("sprite.zip", 0, 0.0);
    eta.sample("sprite.zip", 10u << 20, 1.0);  // 10 MB in 1 s
    CHECK(eta.label(10u << 20, 100u << 20) == "  10.0 MB/s, 0:09 left");
}

TEST_CASE(download_eta_hours_and_kilobytes) {
    DownloadEta eta;
    eta.sample("a.grf", 0, 0.0);
    eta.sample("a.grf", 500u << 10, 1.0);  // 500 KB/s
    CHECK(eta.label(500u << 10, 2000ull << 20) == "  500 KB/s, 1:08:15 left");
}

TEST_CASE(download_eta_resets_on_a_new_file) {
    DownloadEta eta;
    eta.sample("a.zip", 0, 0.0);
    eta.sample("a.zip", 10u << 20, 1.0);
    eta.sample("b.zip", 0, 1.5);
    CHECK(eta.label(0, 100u << 20).empty());
}
