#pragma once

#include <array>
#include <mutex>
#include <set>

namespace wolf::core::input {

// Shared by StreamSession copies, and reset whenever its keyboard is replaced.
// Explicit modifier edges and flags-only modifiers must not release each other.
struct KeyboardModifiers {
  std::mutex mutex;
  std::set<unsigned int> physical;
  std::set<unsigned int> synthetic;
};

template <typename Replace> void replace_keyboard(KeyboardModifiers &state, Replace replace) {
  std::lock_guard lock(state.mutex);
  replace(); // The old device destructor releases its keys.
  state.physical.clear();
  state.synthetic.clear();
}

inline unsigned int canonical_modifier(unsigned int key) {
  switch (key) {
  case 0x10:
    return 0xA0;
  case 0x11:
    return 0xA2;
  case 0x12:
    return 0xA4;
  default:
    return key;
  }
}

inline unsigned int modifier_flag(unsigned int key) {
  key = canonical_modifier(key);
  if (key == 0xA0 || key == 0xA1)
    return 1;
  if (key == 0xA2 || key == 0xA3)
    return 2;
  if (key == 0xA4 || key == 0xA5)
    return 4;
  if (key == 0x5B || key == 0x5C)
    return 8;
  return 0;
}

template <typename Emit> void release_keyboard_modifiers(KeyboardModifiers &state, Emit emit) {
  // The caller holds state.mutex through state changes and emitted edges.
  for (auto key : state.physical)
    emit(key, false);
  for (auto key : state.synthetic)
    if (!state.physical.contains(key))
      emit(key, false);
  state.physical.clear();
  state.synthetic.clear();
}

template <typename Emit>
void keyboard_modifier_event(KeyboardModifiers &state, unsigned int key, bool pressed, unsigned int flags, Emit emit) {
  const auto family = modifier_flag(key);
  if (family) {
    key = canonical_modifier(key);
    if (pressed) {
      // Replace a flags-only modifier with the actual left/right key. When
      // both describe the same key, keep it held without a spurious key-up.
      const bool already_down = state.physical.contains(key) || state.synthetic.contains(key);
      for (auto it = state.synthetic.begin(); it != state.synthetic.end();) {
        if (modifier_flag(*it) == family) {
          if (*it != key)
            emit(*it, false);
          it = state.synthetic.erase(it);
        } else {
          ++it;
        }
      }
      state.physical.insert(key);
      if (!already_down)
        emit(key, true);
    } else {
      state.physical.erase(key);
      state.synthetic.erase(key);
      emit(key, false);
    }
    return;
  }

  for (unsigned int left : std::array<unsigned int, 4>{0xA0, 0xA2, 0xA4, 0x5B}) {
    const auto mask = modifier_flag(left);
    bool physical_down = false;
    for (auto held : state.physical)
      physical_down |= modifier_flag(held) == mask;
    if (!(flags & mask) && state.synthetic.erase(left)) {
      emit(left, false);
    } else if ((flags & mask) && !physical_down && state.synthetic.insert(left).second) {
      emit(left, true);
    }
  }
  // Keep modifiers held after this edge: games poll their state continuously,
  // rather than treating Shift+W as a one-shot text-entry chord.
  emit(key, pressed);
}

} // namespace wolf::core::input
