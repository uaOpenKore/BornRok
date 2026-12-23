#include "core/text/Cluster.hpp"

#include <string>

#include "microtest.hpp"

using namespace uaro;

namespace {
// The text cut into its unbreakable pieces, joined with '|'.
std::string cut(const std::string& s) {
    std::string out;
    for (usize k = 0; k < s.size();) {
        const usize n = clusterLen(s, k);
        if (k) out += '|';
        out += s.substr(k, n);
        k += n;
    }
    return out;
}
}  // namespace

TEST_CASE(cluster_thai_marks_stay_with_their_letter) {
    CHECK(cut("ที่นี่") == "ที่|นี่");
    CHECK(cut("เก่า") == "เก่|า");
    CHECK(cut("น้ำ") == "น้ำ");
}

TEST_CASE(cluster_other_scripts) {
    CHECK(cut("ab c") == "a|b| |c");
    CHECK(cut("Да") == "Д|а");
    CHECK(cut("日本") == "日|本");
    CHECK(cut("हिंदी") == "हिं|दी");
}

TEST_CASE(cluster_leading_vowel_does_not_swallow_a_colour_code) {
    CHECK(cut("เ^FF") == "เ|^|F|F");
}

TEST_CASE(cluster_broken_utf8_ends) {
    CHECK(clusterLen(std::string("\xE0\xB8"), 0) == 2);
    CHECK(clusterLen(std::string("\x80"), 0) == 1);
}
