// The Wi-Fi networks a board knows, so it can be carried from one house to another. The front of
// the list is the one it joined last. No board needed to check this: test/nets_test.py.
#pragma once
#include <string>
#include <utility>
#include <vector>

struct Net {
  std::string ssid, pass;
};

const size_t NETS_MAX = 10;

// The list as one string to keep, each word as <length>:<bytes> (a name or password may hold anything).
std::string writeNets(const std::vector<Net>& nets);
std::vector<Net> readNets(const std::string& text);

const Net* findNet(const std::vector<Net>& nets, const std::string& ssid);
// One it hasn't tried yet: goes last, so it never pushes aside one that works. One it already
// knows is left alone (a mistyped password mustn't replace a good one).
void addNet(std::vector<Net>& nets, const Net& net);
// One that just worked: to the front, with this password.
void joinedNet(std::vector<Net>& nets, const Net& net);
bool forgetNet(std::vector<Net>& nets, const std::string& ssid);

// Which to try, given what's in the air (name, signal): the known ones seen, strongest first.
// None seen (a hidden network doesn't show): all of them, the last joined first.
std::vector<Net> netOrder(const std::vector<Net>& nets, const std::vector<std::pair<std::string, int>>& seen);
