// The language texts (addons.zip): folder names, code pages and byte order marks -> UTF-8 (S. 23.12).
#include <string>
#include <vector>

#include "core/Languages.hpp"
#include "resource/ItemDb.hpp"
#include "resource/LangText.hpp"
#include "microtest.hpp"

using namespace uaro;

static std::string conv(const std::string& s, const char* code) {
    const auto b = langTextToUtf8(std::vector<u8>(s.begin(), s.end()), code);
    return std::string(b.begin(), b.end());
}

TEST_CASE(langtext_folders) {
    CHECK_EQ(langFolderName("de"), std::string("german"));
    CHECK_EQ(langFolderName("uk"), std::string("ukrainian"));
    CHECK_EQ(langFolderName("zh_TW"), std::string("chinese_tw"));
    CHECK_EQ(langFolderName("en"), std::string());
    CHECK_EQ(langFolderName("xx"), std::string());
}

TEST_CASE(ui_language_of_the_system) {
    CHECK_EQ(uiLanguageFor("uk-UA"), std::string("uk"));
    CHECK_EQ(uiLanguageFor("ru_RU.UTF-8"), std::string("ru"));
    CHECK_EQ(uiLanguageFor("PT-br"), std::string("pt"));
    CHECK_EQ(uiLanguageFor("zh-CN"), std::string("zh"));
    CHECK_EQ(uiLanguageFor("zh"), std::string("zh"));
    CHECK_EQ(uiLanguageFor("zh-Hans-HK"), std::string("zh"));
    CHECK_EQ(uiLanguageFor("zh-TW"), std::string("zh_TW"));
    CHECK_EQ(uiLanguageFor("zh-Hant"), std::string("zh_TW"));
    CHECK_EQ(uiLanguageFor("nn-NO"), std::string("nb"));
    CHECK_EQ(uiLanguageFor("fil-PH"), std::string("fil"));
    CHECK_EQ(uiLanguageFor("be-BY"), std::string());  // no such translation
    CHECK_EQ(uiLanguageFor("C"), std::string());
    CHECK_EQ(uiLanguageFor(""), std::string());
}

TEST_CASE(ui_language_offer) {
    CHECK_EQ(languageToOffer("uk-UA", "en"), std::string("uk"));
    CHECK_EQ(languageToOffer("uk-UA", "uk"), std::string());
    CHECK_EQ(languageToOffer("zh-TW", "zh"), std::string("zh_TW"));
    CHECK_EQ(languageToOffer("be-BY", "en"), std::string());  // nothing to switch to
}

TEST_CASE(langtext_code_pages) {
    CHECK_EQ(conv("Gr\xfc\xdf" "e \x80", "de"), std::string("Gr\xc3\xbc\xc3\x9f" "e \xe2\x82\xac"));
    CHECK_EQ(conv("A\xf0\xfdrl\xfdk", "tr"), std::string("A\xc4\x9f\xc4\xb1rl\xc4\xb1k"));
    CHECK_EQ(conv("\xcc\xe5\xf7", "ru"), std::string("\xd0\x9c\xd0\xb5\xd1\x87"));                // Меч
    CHECK_EQ(conv("\xcc\xb3\xf7", "uk"), std::string("\xd0\x9c\xd1\x96\xd1\x87"));                // Міч
    CHECK_EQ(conv("\xb9\xea", "pl"), std::string("\xc4\x85\xc4\x99"));                            // ąę
    CHECK_EQ(conv("\xb0\xcb", "ko"), std::string("\xea\xb2\x80"));                                // 검
    CHECK_EQ(conv("\x8c\x95", "ja"), std::string("\xe5\x89\xa3"));                                // 剣
    CHECK_EQ(conv("\xbd\xa3", "zh"), std::string("\xe5\x89\x91"));                                // 剑
    CHECK_EQ(conv("\xbc\x43", "zh_TW"), std::string("\xe5\x8a\x8d"));                             // 劍
}

TEST_CASE(langtext_unicode_files) {
    const std::string mech = "\xd0\x9c\xd0\xb5\xd1\x87";
    CHECK_EQ(conv("\xef\xbb\xbf" + mech, "ru"), mech);                                  // UTF-8 with a BOM
    CHECK_EQ(conv(mech, "ru"), mech);                                                  // without one
    CHECK_EQ(conv(std::string("\xff\xfe\x1c\x04\x35\x04\x47\x04", 8), "ru"), mech);    // UTF-16 LE
    CHECK_EQ(conv(std::string("\xfe\xff\x04\x1c\x04\x35\x04\x47", 8), "ru"), mech);    // UTF-16 BE
    CHECK_EQ(conv(mech + "\n\xcc\xe5\xf7\n", "ru"), mech + "\n" + mech + "\n");          // a line of each
}

TEST_CASE(langtext_multibyte_trail_is_not_a_delimiter) {
    // cp932 0x83 0x5F (ダ) ends in '_', which the name table turns into a space: decode first, parse after
    const std::string t = "501#\x83\x5f_x#\n";
    const auto m = ItemDb::parseTable(langTextToUtf8(std::vector<u8>(t.begin(), t.end()), "ja"), true);
    CHECK_EQ(m.at(501), std::string("\xe3\x83\x80 x"));
}
