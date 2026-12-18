#include "helpers/keyboard_modifiers.hpp"
#include <cassert>
#include <iostream>
#include <utility>
#include <vector>

using namespace wolf::core::input;
using Edge = std::pair<unsigned int, bool>;

int main() {
  // Exercise exactly the helper used by keyboard_key(), without requiring
  // a streaming client, an input device, or the complete server toolchain.
  for (unsigned int left : {0xA0, 0xA2, 0xA4, 0x5B}) {
    for (unsigned int modifier : {left, left + 1}) {
      KeyboardModifiers state;
      std::vector<Edge> edges;
      auto emit = [&](unsigned int key, bool down) { edges.emplace_back(key, down); };
      auto flags = modifier_flag(modifier);
      keyboard_modifier_event(state, modifier, true, flags, emit);
      keyboard_modifier_event(state, 0x57, true, flags, emit);
      keyboard_modifier_event(state, 0x57, true, flags, emit); // key repeat
      keyboard_modifier_event(state, 0x57, false, flags, emit);
      assert((edges == std::vector<Edge>{{modifier, true}, {0x57, true}, {0x57, true}, {0x57, false}}));
      keyboard_modifier_event(state, modifier, false, 0, emit);
      assert(edges.back() == Edge(modifier, false));
      assert(state.physical.empty() && state.synthetic.empty());
    }
  }
  {
    KeyboardModifiers state;
    std::vector<Edge> edges;
    auto emit = [&](unsigned int key, bool down) { edges.emplace_back(key, down); };
    keyboard_modifier_event(state, 0x10, true, 1, emit); // generic Shift alias
    keyboard_modifier_event(state, 0xA0, true, 1, emit); // no duplicate down
    keyboard_modifier_event(state, 0x57, true, 1, emit);
    keyboard_modifier_event(state, 0x10, false, 0, emit);
    assert((edges == std::vector<Edge>{{0xA0, true}, {0x57, true}, {0xA0, false}}));
  }
  {
    KeyboardModifiers state;
    std::vector<Edge> edges;
    auto emit = [&](unsigned int key, bool down) { edges.emplace_back(key, down); };
    keyboard_modifier_event(state, 0x57, true, 1, emit); // flags-only client
    keyboard_modifier_event(state, 0x57, false, 1, emit);
    assert((edges == std::vector<Edge>{{0xA0, true}, {0x57, true}, {0x57, false}}));
    keyboard_modifier_event(state, 0x44, true, 0, emit);
    assert(edges[3] == Edge(0xA0, false));
    assert(state.synthetic.empty());
  }
  {
    KeyboardModifiers state;
    std::vector<Edge> edges;
    auto emit = [&](unsigned int key, bool down) { edges.emplace_back(key, down); };
    keyboard_modifier_event(state, 0x57, true, 1, emit);
    keyboard_modifier_event(state, 0xA1, true, 1, emit);
    assert((edges == std::vector<Edge>{{0xA0, true}, {0x57, true}, {0xA0, false}, {0xA1, true}}));
    keyboard_modifier_event(state, 0x57, false, 0, emit);
    assert(state.physical.contains(0xA1));
    assert(state.synthetic.empty());
    release_keyboard_modifiers(state, emit);
    assert(edges.back() == Edge(0xA1, false));
  }
  {
    KeyboardModifiers state;
    std::vector<Edge> edges;
    auto emit = [&](unsigned int key, bool down) { edges.emplace_back(key, down); };
    keyboard_modifier_event(state, 0x57, true, 1, emit);
    keyboard_modifier_event(state, 0xA0, true, 1, emit);
    assert(edges.size() == 2); // synthetic -> physical does not release Shift
    keyboard_modifier_event(state, 0xA1, true, 1, emit);
    keyboard_modifier_event(state, 0xA0, false, 1, emit);
    keyboard_modifier_event(state, 0x57, false, 1, emit);
    assert(state.physical.contains(0xA1) && state.synthetic.empty());
    release_keyboard_modifiers(state, emit); // Wolf UI shortcut
    assert(edges.back() == Edge(0xA1, false));
    assert(state.physical.empty());
    keyboard_modifier_event(state, 0xA0, true, 1, emit);
    replace_keyboard(state, [] {}); // new lobby / reconnect
    assert(state.physical.empty() && state.synthetic.empty());
    keyboard_modifier_event(state, 0xA0, true, 1, emit);
    assert(edges.back() == Edge(0xA0, true));
  }
  std::cout << "keyboard modifier regression tests passed\n";
}
