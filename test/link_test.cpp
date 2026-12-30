// link <text>: prints "ok\n<server>\n<key>\n<house>" or "no\n<why>". test/link_test.py drives it.
#include <cstdio>
#include "../src/link.h"

int main(int argc, char** argv) {
  Link l;
  std::string why = readLink(argc > 1 ? argv[1] : "", l);
  if (why.size()) printf("no\n%s\n", why.c_str());
  else printf("ok\n%s\n%s\n%s\n", l.server.c_str(), l.key.c_str(), l.house.c_str());
  return 0;
}
