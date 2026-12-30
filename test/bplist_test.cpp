// Built on a Mac by test/bplist_test.py: reads a binary plist (hex), and writes it again (hex).
#include <stdio.h>
#include <string>

#include "../src/bplist.h"

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::string in;
  for (const char* s = argv[1]; s[0] && s[1]; s += 2) {
    unsigned v;
    sscanf(s, "%2x", &v);
    in += char(v);
  }
  Plist p;
  if (!bplist_read(in, p)) {
    printf("UNREADABLE\n");
    return 0;
  }
  for (unsigned char c : bplist_write(p)) printf("%02x", c);
  printf("\n");
  return 0;
}
