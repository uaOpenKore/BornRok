// An upscale stopped halfway is kept and taken up again (S. 26.12).
#include "microtest.hpp"
#include "upscale/UpscalePart.hpp"

using namespace uaro;

TEST_CASE(upscale_part_goes_on_at_its_row) {
    upscale::Part p;
    p.factor = 2;
    p.src.assign(10 * 2 * 6 * 2 * 4, 7);          // the x2 of a 10 x 6 image
    p.out.assign(10 * 4 * 6 * 4 * 4, 9);          // room for its x4
    p.rows = 5;
    texcache::Entry e = upscale::packPart(std::move(p), 10, 6);
    CHECK_EQ(e.rgba.size(), usize(10 * 4 * 4 * 10));  // the done rows only
    const auto back = upscale::unpackPart(std::move(e), 10, 6, 4);
    CHECK(back.has_value());
    CHECK_EQ(back->factor, 2);
    CHECK_EQ(back->rows, 5);
    CHECK_EQ(back->src.size(), usize(10 * 2 * 6 * 2 * 4));
}

TEST_CASE(upscale_part_first_pass_and_whole) {
    upscale::Part p;
    p.out.assign(8 * 2 * 8 * 2 * 4, 1);
    p.rows = 3;
    auto a = upscale::unpackPart(upscale::packPart(std::move(p), 8, 8), 8, 8, 2);
    CHECK(a.has_value());
    CHECK_EQ(a->rows, 3);
    upscale::Part q;
    q.whole = true;
    q.factor = 4;
    q.src.assign(8 * 4 * 8 * 4 * 4, 1);
    auto b = upscale::unpackPart(upscale::packPart(std::move(q), 8, 8), 8, 8, 4);
    CHECK(b.has_value());
    CHECK(b->whole);
}

TEST_CASE(upscale_part_of_something_else_is_refused) {
    const auto part = [] {
        upscale::Part p;
        p.out.assign(8 * 2 * 8 * 2 * 4, 1);
        p.rows = 3;
        return upscale::packPart(std::move(p), 8, 8);
    };
    CHECK(!upscale::unpackPart(part(), 8, 9, 4).has_value());
    auto e = part();
    e.rgba.pop_back();
    CHECK(!upscale::unpackPart(std::move(e), 8, 8, 4).has_value());
    e = part();
    e.fmt = 4;  // past the factor wanted
    CHECK(!upscale::unpackPart(std::move(e), 8, 8, 4).has_value());
    e = part();
    e.keyed = 9;  // more rows than it has
    CHECK(!upscale::unpackPart(std::move(e), 8, 8, 4).has_value());
}
