#pragma once

namespace uaro::ui {

// Which item window takes a dropped item: 1 bag, 3 storage, 4 cart (the GameScene dragSrc_ numbering), 0 none.
// over*: the cursor is inside that window's last drawn rect (a closed window can leave a stale rect behind).
// top: the item window on top under the cursor (1/3/4), or 0 / -1 when the top one is another window or none.
// The window on top wins, so a cart lying over the bag takes the drop (S. 15.12: storage -> cart fell into
// the bag); without one on top the old order stands: bag, storage, cart.
inline int itemDropTarget(bool overBag, bool overStorage, bool overCart, int top) {
    if (top == 1 || top == 3 || top == 4) return top;
    if (overBag) return 1;
    if (overStorage) return 3;
    if (overCart) return 4;
    return 0;
}

}  // namespace uaro::ui
