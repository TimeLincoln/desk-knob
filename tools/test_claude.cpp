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
  assert(!Claude::isSound(("KP " + id + "\tsession").c_str()) && !Claude::isSound(("KW " + id + "\twhy").c_str()));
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
  say("KL 2"), say("KI 0\t0a1b2c3d\t2\t40\t123\t1\tOpus\tone"), say("KI 1\t11111111\t1\t-1\t-1\t0\t\ttwo words");
  assert(!k.sessionCount && say("KJ") == Claude::LIST && k.sessionCount == 2 && k.count(2) == 1 && k.count(1) == 1);
  assert(k.session("0a1b2c3d")->canStop && k.session("0a1b2c3d")->cents == 123 && !strcmp(k.sessions[1].name, "two words") && k.sessions[1].context == -1 && !k.session(""));
  say("KL 2"), say("KI 1\t22222222\t1\t-1\t-1\t0\t\tlost its first"), say("KL 0"), say("KJ");
  assert(!k.sessionCount);
  say("KU hello"), say("KG claude\tClaude\tFFBFAC"), assert(k.hasText());
  assert(say("KG opencode\tOpenCode\tA0C8FF") == Claude::AGENT && !k.hasText() && !strcmp(k.name, "OpenCode") && k.color == 0xA0C8FF);
  {  // a long piece of work is told once, a short one not, and waiting is part of it
    auto list = [&](int a, int b) { say("KL 2"), say("KI 0\taaaaaaaa\t" + to_string(a) + "\t1\t1\t0\t\tA"), say("KI 1\tbbbbbbbb\t" + to_string(b) + "\t1\t1\t0\t\tB"), say("KJ"); };
    list(1, 0), assert(!k.finished(1000));
    list(2, 1), assert(!k.finished(170000));
    list(0, 0);
    const char *name = k.finished(1000 + 5 * 60000);
    assert(name && !strcmp(name, "A") && k.finishedMinutes == 5);
    list(0, 0), assert(!k.finished(900000));
    list(1, 0), assert(!k.finished(1000000)), list(0, 0), assert(!k.finished(1100000));
    say("KL 0"), say("KJ");
  }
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
  for (const char *sound : {"KP 22050", "KP end 4", "KP 0", "KP go", "KW 0 *AAAA", "KW 12 AAAA"}) assert(Claude::isSound(sound));
  puts("claude ok");
}
