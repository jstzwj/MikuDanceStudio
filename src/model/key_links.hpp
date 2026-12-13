#pragma once

namespace mikudancestudio::mdl {

// A zero successor still updates the previous link of slot zero on deletion.
// Moving a frame-one key into its track head has different tail handling.
template <class Key> void UnlinkKey(Key* keys, const Key& key) {
    const auto previous = key.previous;
    const auto next = key.next;
    keys[previous].next = next;
    keys[next].previous = previous;
}

} // namespace mikudancestudio::mdl
