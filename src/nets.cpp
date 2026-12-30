#include "nets.h"

#include <algorithm>

std::string writeNets(const std::vector<Net>& nets) {
  std::string s;
  for (auto& n : nets)
    for (auto* w : {&n.ssid, &n.pass}) s += std::to_string(w->size()) + ":" + *w;
  return s;
}

static bool readWord(const std::string& s, size_t& at, std::string& w) {
  size_t len = 0, i = at;
  while (i < s.size() && s[i] >= '0' && s[i] <= '9' && len < 1000) len = len * 10 + (s[i++] - '0');
  if (i == at || i >= s.size() || s[i] != ':' || len > s.size() - i - 1) return false;
  w = s.substr(i + 1, len);
  at = i + 1 + len;
  return true;
}

std::vector<Net> readNets(const std::string& text) {
  std::vector<Net> nets;
  size_t at = 0;
  Net n;
  while (nets.size() < NETS_MAX && readWord(text, at, n.ssid) && readWord(text, at, n.pass)) nets.push_back(n);
  return nets;
}

const Net* findNet(const std::vector<Net>& nets, const std::string& ssid) {
  for (auto& n : nets)
    if (n.ssid == ssid) return &n;
  return nullptr;
}

bool forgetNet(std::vector<Net>& nets, const std::string& ssid) {
  for (auto it = nets.begin(); it != nets.end(); ++it)
    if (it->ssid == ssid) {
      nets.erase(it);
      return true;
    }
  return false;
}

void addNet(std::vector<Net>& nets, const Net& net) {
  if (findNet(nets, net.ssid)) return;
  if (nets.size() >= NETS_MAX) nets.pop_back();
  nets.push_back(net);
}

void joinedNet(std::vector<Net>& nets, const Net& net) {
  Net n = net;  // it may be one of the list's own
  forgetNet(nets, n.ssid);
  nets.insert(nets.begin(), n);
  if (nets.size() > NETS_MAX) nets.pop_back();
}

std::vector<Net> netOrder(const std::vector<Net>& nets, const std::vector<std::pair<std::string, int>>& seen) {
  std::vector<std::pair<int, Net>> here;
  for (auto& n : nets) {
    int best = -1000;
    for (auto& s : seen)
      if (s.first == n.ssid) best = std::max(best, s.second);
    if (best > -1000) here.push_back({best, n});
  }
  if (here.empty()) return nets;
  std::stable_sort(here.begin(), here.end(), [](const std::pair<int, Net>& a, const std::pair<int, Net>& b) { return a.first > b.first; });
  std::vector<Net> order;
  for (auto& h : here) order.push_back(h.second);
  return order;
}
