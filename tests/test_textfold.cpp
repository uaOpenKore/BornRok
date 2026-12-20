// Case-insensitive settings search (S. 20.12): any script's capitals fold to lower case.
#include <string>

#include "core/TextFold.hpp"
#include "microtest.hpp"

using namespace uaro;

TEST_CASE(textfold_ascii_and_latin) {
    CHECK_EQ(foldCase("Lazy UPSCALE"), std::string("lazy upscale"));
    CHECK_EQ(foldCase("\xC3\x89T\xC3\x89"), std::string("\xC3\xA9t\xC3\xA9"));  // ÉTÉ -> été
    CHECK_EQ(foldCase("\xC5\x81\xC3\x93" "D\xC5\xB9"), std::string("\xC5\x82\xC3\xB3" "d\xC5\xBA"));  // ŁÓDŹ -> łódź
}

TEST_CASE(textfold_cyrillic_greek) {
    // ПРОЗРАЧНОСТЬ Ёж -> прозрачность ёж
    CHECK_EQ(foldCase("\xD0\x9F\xD0\xA0\xD0\x9E\xD0\x97\xD0\xA0\xD0\x90\xD0\xA7\xD0\x9D\xD0\x9E\xD0\xA1\xD0\xA2\xD0\xAC "
                      "\xD0\x81\xD0\xB6"),
             std::string("\xD0\xBF\xD1\x80\xD0\xBE\xD0\xB7\xD1\x80\xD0\xB0\xD1\x87\xD0\xBD\xD0\xBE\xD1\x81\xD1\x82\xD1\x8C "
                         "\xD1\x91\xD0\xB6"));
    CHECK_EQ(foldCase("\xCE\x9A\xCE\x91\xCE\x9C"), std::string("\xCE\xBA\xCE\xB1\xCE\xBC"));  // ΚΑΜ -> καμ
    CHECK_EQ(foldCase("\xD0\x87\xD0\x86"), std::string("\xD1\x97\xD1\x96"));  // ЇІ -> її
}

TEST_CASE(textfold_leaves_cjk_and_broken_bytes) {
    CHECK_EQ(foldCase("\xE6\xB7\xA1\xE5\x8C\x96 X"), std::string("\xE6\xB7\xA1\xE5\x8C\x96 x"));  // 淡化 X
    CHECK_EQ(foldCase(std::string("A\xFF" "B")), std::string("a\xFF" "b"));
}
