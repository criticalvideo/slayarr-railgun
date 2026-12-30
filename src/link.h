// A railgun's link, as slayarr's Settings > Railguns makes it:
//     https://tv.example.com/tv/#railgun=<key>&house=<what the house is called>
// It carries all a board needs to call a slayarr server: where it is (the cast server is at
// /cast on the same address), the board's own key, and the house's name. Pasted into the
// board's set-up page. No board needed to check this: test/link_test.py runs it on a Mac.
#pragma once
#include <string>

struct Link {
  std::string server, key, house;  // server: https://tv.example.com/cast
};

// "" when text is one (out is filled in), else what's wrong, in words for whoever pasted it.
std::string readLink(const std::string& text, Link& out);
