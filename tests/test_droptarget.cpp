#include "core/DropTarget.hpp"

#include "microtest.hpp"

using namespace uaro;

// Bag 1, storage 3, cart 4 (the dragSrc_ numbering). S. 15.12 (0.0.225): storage -> cart fell into the bag.
TEST_CASE(droptarget_top_window_wins) {
    // The cart is on top of the bag under the cursor: the cart takes the drop, not the bag.
    CHECK_EQ(ui::itemDropTarget(true, false, true, 4), 4);
    // The bag rect is stale (window closed) but the cursor is over the cart: the cart.
    CHECK_EQ(ui::itemDropTarget(true, false, true, 4), 4);
    // The bag on top of the cart: the bag.
    CHECK_EQ(ui::itemDropTarget(true, false, true, 1), 1);
    // The storage on top.
    CHECK_EQ(ui::itemDropTarget(true, true, true, 3), 3);
}

TEST_CASE(droptarget_no_item_window_on_top) {
    // Some other window / nothing known on top: the old order (bag, storage, cart).
    CHECK_EQ(ui::itemDropTarget(false, false, true, 0), 4);
    CHECK_EQ(ui::itemDropTarget(false, true, true, -1), 3);
    CHECK_EQ(ui::itemDropTarget(true, true, false, 0), 1);
    CHECK_EQ(ui::itemDropTarget(false, false, false, 0), 0);
}
