// Checks what the knob makes of the lines about Claude: g++ -o /tmp/test_claude tools/test_claude.cpp && /tmp/test_claude
#include <assert.h>
#include <math.h>
#include <algorithm>
#include <string>
#include "../src/ui.h"
#include "../src/claude.h"
using namespace std;
static Claude k;
static Claude::News say(string s) { return k.line(&s[0]); }
static void ask(string id, string text, int whole = 1) {
  say("KP " + id + "\tsession\tBash\t" + to_string(whole) + "\t1"), say("KW " + id + "\twhy"), say("KQ " + id + "\t0\t" + text);
}
int main() {
  say("KS idle");
  assert(k.online && k.state == Claude::IDLE);
  say("KS working\tReading");
  assert(k.state == Claude::WORKING && !strcmp(k.note, "Reading"));
  say("KU question"), say("KT 0\tone "), say("KT 1\ttwo"), say("KE 2");
  assert(!strcmp(k.answer, "one two") && k.complete && k.lineCount == 3);
  say("KT 0\tnew"), say("KE 1");
  assert(!strcmp(k.answer, "new"));
  // every character of a text is in a line, except the space or new line it was cut at
  const string text = "a b\x1e\x1e" + string(200, 'W') + " end";
  Ui::Line l[50];
  const int n = Ui::wrap(kTiny, text.c_str(), 200, l, 50, 0);
  size_t at = 0;
  for (int i = 0; i < n; i++) {
    const size_t start = l[i].start - text.c_str();
    assert(start == at || (start == at + 1 && (text[at] == ' ' || text[at] == 0x1e)));
    at = start + l[i].bytes;
  }
  assert(at == text.size());
  // requests: in order, taken back, a missing part never shows, too many are left out, a full text can't be allowed
  ask("00000001", "first"), ask("00000002", "second");
  assert(!strcmp(k.first()->text, "first"));
  say("KO 00000001");
  assert(!strcmp(k.first()->text, "second") && k.first()->lines[0].start == k.first()->text);
  say("KO 00000002");
  assert(!k.first());
  say("KP 00000003\ts\tBash\t1\t2"), say("KQ 00000003\t1\tpart");
  assert(!k.first());
  say("KO 00000003");
  for (int i = 1; i <= 6; i++) ask("1000000" + to_string(i), "x");
  assert(!strcmp(k.asked[3].id, "10000004"));
  k.offline();
  assert(!k.first() && !k.online);
  ask("20000000", string(Asking::TEXT + 10, 'a'));
  assert(k.first() && !k.first()->whole);
  k.offline();
  string rows;
  for (int i = 0; i < Asking::LINES + 5; i++) rows += "a\x1e";
  ask("20000001", rows);
  assert(k.first() && !k.first()->whole);
  k.offline();
  ask("20000002", "short", 0);
  assert(!k.first()->whole);
  puts("claude ok");
}
