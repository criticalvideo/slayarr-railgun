// Run by nets_test.py.
#include <cassert>
#include <cstdio>

#include "../src/nets.h"

int main() {
  std::vector<Net> l;
  joinedNet(l, {"Home", "h1"});
  addNet(l, {"Mom: 5\n\"", "a:b 3:"});  // added from home, never joined yet
  assert(l.size() == 2 && l[0].ssid == "Home");
  addNet(l, {"Home", "typo"});  // a known one isn't overwritten by a try
  assert(findNet(l, "Home")->pass == "h1");

  auto back = readNets(writeNets(l));
  assert(back.size() == 2 && back[1].ssid == "Mom: 5\n\"" && back[1].pass == "a:b 3:");
  assert(readNets("").empty() && readNets("junk").empty() && readNets("99:x").empty() && readNets("1:a").empty());
  assert(readNets("1:a0:999999999999999999:x").size() == 1);

  auto o = netOrder(l, {{"Other", -30}, {"Mom: 5\n\"", -70}});
  assert(o.size() == 1 && o[0].pass == "a:b 3:");  // at mom's: hers only
  o = netOrder(l, {{"Home", -80}, {"Mom: 5\n\"", -70}, {"Home", -40}});
  assert(o.size() == 2 && o[0].ssid == "Home");  // both: the stronger
  o = netOrder(l, {});
  assert(o.size() == 2 && o[0].ssid == "Home");  // nothing seen: the last joined first

  joinedNet(l, l[1]);
  assert(l.size() == 2 && l[0].ssid == "Mom: 5\n\"");
  joinedNet(l, {"Home", "h2"});  // a new password that worked
  assert(l.size() == 2 && l[0].pass == "h2");
  assert(forgetNet(l, "Home") && !forgetNet(l, "Home") && l.size() == 1);

  for (int i = 0; i < 20; i++) addNet(l, {"n" + std::to_string(i), ""});
  assert(l.size() == NETS_MAX && findNet(l, "n19") && findNet(l, "Mom: 5\n\""));
  joinedNet(l, {"new", "p"});
  assert(l.size() == NETS_MAX && l[0].ssid == "new");
  puts("nets: ok");
}
