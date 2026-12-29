#pragma once
// The languages of the client's own texts (texts/<code>.cfg), for the settings list and the start-up question.
#include <string>
#include <string_view>

#include "core/Types.hpp"

namespace uaro {

struct UiLanguage {
    const char* code;  // the file's name, stored in game.cfg
    const char* name;  // as the lists show it
};

inline constexpr UiLanguage kUiLanguages[] = {
    {"en", "English"},
    {"ru", "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9"},
    {"uk", "\xD0\xA3\xD0\xBA\xD1\x80\xD0\xB0\xD1\x97\xD0\xBD\xD1\x81\xD1\x8C\xD0\xBA\xD0\xB0"},
    {"de", "Deutsch"},
    {"fr", "Francais"},
    {"es", "Espanol"},
    {"pt", "Portugues"},
    {"it", "Italiano"},
    {"pl", "Polski"},
    {"nl", "Nederlands"},
    {"cs", "Cestina"},
    {"sk", "Slovencina"},
    {"sr", "\xD0\xA1\xD1\x80\xD0\xBF\xD1\x81\xD0\xBA\xD0\xB8"},
    {"ro", "Romana"},
    {"el", "Greek"},
    {"hu", "Magyar"},
    {"fi", "Suomi"},
    {"sv", "Svenska"},
    {"da", "Dansk"},
    {"nb", "Norsk"},
    {"tr", "Turkce"},
    {"id", "Indonesia"},
    {"vi", "Vietnamese"},
    {"th", "Thai"},
    {"hi", "Hindi"},
    {"ar", "Arabic"},
    {"he", "Hebrew"},
    {"ja", "Japanese"},
    {"ko", "Korean"},
    {"zh", "Chinese"},
    {"zh_TW", "Chinese (TW)"},
    {"ms", "Melayu"},
    {"hr", "Hrvatski"},
    {"fa", "Farsi"},
    {"fil", "Filipino"},
};
inline constexpr int kUiLanguageCount = static_cast<int>(sizeof(kUiLanguages) / sizeof(kUiLanguages[0]));

// The client's language for an OS locale ("uk", "pt-BR", "zh-Hant-TW", "nn_NO"), "" when there is no translation.
inline std::string uiLanguageFor(std::string_view locale) {
    std::string lang, rest;  // "zh", "-hant-tw"
    for (const char c : locale) {
        if (c == '.' || c == '@') break;  // "ru_RU.UTF-8"
        const char l = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == '_' ? '-' : c;
        (l == '-' || !rest.empty() ? rest : lang) += l;
    }
    if (lang == "zh") {
        for (const char* s : {"-hant", "-tw", "-hk", "-mo"})
            if (rest.find(s) != std::string::npos && rest.find("-hans") == std::string::npos) return "zh_TW";
        return "zh";
    }
    // other names of the same languages
    if (lang == "no" || lang == "nn") lang = "nb";
    else if (lang == "iw") lang = "he";
    else if (lang == "in") lang = "id";
    else if (lang == "tl") lang = "fil";
    for (const UiLanguage& l : kUiLanguages)
        if (lang == l.code) return lang;
    return {};
}

// The language to offer at the start, "" for none: the system's one, if the client has it and shows another one.
inline std::string languageToOffer(std::string_view locale, const std::string& client) {
    std::string sys = uiLanguageFor(locale);
    if (sys == client) sys.clear();
    return sys;
}

}  // namespace uaro
