#include "core/PrepStats.hpp"

#include <thread>

#include "microtest.hpp"

using namespace uaro;

namespace {
void spin(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
    }
}
}  // namespace

// A scope counts its own time without the scopes inside it; nothing is counted with no stats bound; a helper
// thread bound to the same stats adds to them and to the pool time.
TEST_CASE(prepstat_nested_scopes_are_exclusive) {
    {
        prepstat::Timer t(prepstat::Decode);  // nothing bound: no effect
        spin(2);
    }
    prepstat::Stats s;
    {
        prepstat::Bind b(&s);
        prepstat::Timer outer(prepstat::Mips);
        spin(20);
        {
            prepstat::Timer inner(prepstat::Bc);
            spin(30);
        }
    }
    const double mips = s.ns[prepstat::Mips] / 1e6, bc = s.ns[prepstat::Bc] / 1e6;
    CHECK(bc >= 29.0 && bc < 60.0);
    CHECK(mips >= 19.0 && mips < 29.0);  // without the inner 30 ms
    CHECK(s.ns[prepstat::Decode] == 0);
    std::thread th([&] { prepstat::onHelper(&s, [] { prepstat::Timer t(prepstat::Decode); spin(10); }); });
    th.join();
    CHECK(s.ns[prepstat::Decode] / 1e6 >= 9.0);
    CHECK(s.poolNs / 1e6 >= 9.0);
    CHECK(prepstat::t_cur == nullptr);  // unbound again
}
