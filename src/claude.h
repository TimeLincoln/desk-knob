// What the knob knows of the Claude on the computer (host/knob_claude.py, where the lines are described): the question it heard, its answer,
// and what the sessions ask permission for. Text wraps into lines once, when it arrives. No Arduino calls: tools/test_claude.cpp runs it.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <new>
#include "ui.h"

struct Asking {  // a session waits for permission
  static constexpr int TEXT = 2000, LINES = 160;
  char id[9] = "", session[44] = "", tool[44] = "", why[200] = "", text[TEXT] = "";
  bool whole = false, laid = false;
  int parts = 0, got = 0, lineCount = 0;
  Ui::Line lines[LINES];
  void clear() { new (this) Asking; }  // in place: a copy would need 4 KB of stack
  bool ready() const { return id[0] && parts > 0 && got == parts; }
};

struct Session {  // one of the computer's Claude Code sessions
  char id[9] = "", model[24] = "", name[48] = "";
  int state = 0, context = -1, cents = -1;  // state: 0 idle, 1 working, 2 waiting for the user; -1: not known
  bool canStop = false;
};

struct History {  // what was said in the session that is open
  static constexpr int ROOM = 8000, LINES = 500;
  char key[9] = "", text[ROOM] = "", coming[ROOM] = "", note[48] = "";  // note: what became of what was said to it
  bool here = false;
  Ui::Line lines[LINES];
  int lineCount = 0;
  void open(const char *session) { snprintf(key, sizeof key, "%s", session), here = false, text[0] = coming[0] = note[0] = 0, lineCount = 0; }
  void lay() {
    lineCount = 0;
    for (char *turn = text; turn && *turn;) {
      char *next = strchr(turn, 0x1d);
      if (next) *next++ = 0;
      if (lineCount && lineCount < LINES) lines[lineCount++] = {"", 0, 0, true};
      lineCount += Ui::wrap(kSmall, turn + 1, Ui::READ_WIDTH, lines + lineCount, LINES - lineCount, *turn == 'u');
      turn = next;
    }
  }
};

struct Claude {
  enum State { IDLE, HEARING, THINKING, WORKING, PROBLEM };
  static constexpr int ANSWER = 8000, LINES = 500, ASKED = 4;
  bool online = false;  // a computer with it is there
  char agent[16] = "claude", name[20] = "Claude";  // which one it is: the user chooses on the computer
  uint32_t color = 0xFFBFAC;
  State state = IDLE;
  char note[130] = "", heard[700] = "", answer[ANSWER] = "";
  bool complete = false;
  Ui::Line lines[LINES];
  int lineCount = 0;
  Asking asked[ASKED];
  static constexpr int SESSIONS = 12;
  Session sessions[SESSIONS], coming[SESSIONS];
  int sessionCount = 0, comingCount = 0;
  History history;

  // Notes that a session finished something long. Called with every new list, before the next; the name, or null.
  static constexpr uint32_t LONG_MS = 180000;
  const char *finished(uint32_t now) {
    const char *found = nullptr;
    Busy next[SESSIONS];
    for (int i = 0; i < sessionCount; i++) {
      const Session &s = sessions[i];
      const Busy *was = nullptr;
      for (const Busy &b : busy)
        if (s.id[0] && !strcmp(b.id, s.id)) was = &b;
      if (s.state) {  // waiting for the user is part of the work
        set(next[i].id, s.id);
        next[i].since = was ? was->since : now;
      } else if (was && now - was->since >= LONG_MS) {
        found = s.name, finishedMinutes = (now - was->since) / 60000;
      }
    }
    for (int i = 0; i < SESSIONS; i++) busy[i] = next[i];
    return found;
  }
  uint32_t finishedMinutes = 0;

  int count(int state) const {
    int n = 0;
    for (int i = 0; i < sessionCount; i++) n += sessions[i].state == state;
    return n;
  }
  const Session *session(const char *id) const {
    for (int i = 0; i < sessionCount; i++)
      if (id[0] && !strcmp(sessions[i].id, id)) return &sessions[i];
    return nullptr;
  }

  bool hasText() const { return heard[0] || answer[0]; }
  Asking *first() { return asked[0].ready() ? &asked[0] : nullptr; }
  void forget(const char *id) {
    for (int i = 0; i < ASKED; i++)
      if (!strcmp(asked[i].id, id) && id[0]) {
        for (int j = i; j + 1 < ASKED; j++) asked[j] = asked[j + 1], relay(asked[j]);
        asked[ASKED - 1].clear();
        return;
      }
  }
  void offline() {
    online = false;
    state = IDLE;
    for (Asking &a : asked) a.clear();
    sessionCount = 0;
  }
  void clearText() { heard[0] = answer[0] = note[0] = 0, lineCount = 0, state = IDLE; }

  // KP and KW are used twice: for an answer read aloud, and for what a session asks permission for. Only the latter has tabs.
  static bool isSound(const char *line) { return (line[1] == 'P' || line[1] == 'W') && !strchr(line, '\t'); }

  // Takes a line that starts with K; the return says what is new.
  enum News { NOTHING, STATE, TEXT_NEW, TEXT_MORE, ASKS, LIST, AGENT, HISTORY, NOTE };
  News line(char *line) {
    char *rest = line[1] && line[2] == ' ' ? line + 3 : line + strlen(line);
    switch (line[1]) {
      case 'S': {
        static const char *const names[] = {"idle", "hearing", "thinking", "working", "problem"};
        const char *name = field(rest);
        for (int i = 0; i < 5; i++)
          if (!strcmp(name, names[i])) state = (State)i;
        set(note, field(rest));
        online = true;
        return STATE;
      }
      case 'U':
        set(heard, rest);
        answer[0] = 0;
        lay();
        return TEXT_NEW;
      case 'T': {
        const int n = atoi(field(rest));
        if (!n) answer[0] = 0, complete = false;
        add(answer, rest);
        return NOTHING;
      }
      case 'E':
        complete = true;
        lay();
        return TEXT_MORE;
      case 'P': {
        const char *id = field(rest);
        if (strlen(id) != 8) return NOTHING;
        Asking *a = find(id);
        if (!a) a = find("");
        if (!a) return NOTHING;  // more than it can keep: they stay on the computer
        a->clear();
        set(a->id, id), set(a->session, field(rest)), set(a->tool, field(rest));
        a->whole = atoi(field(rest)) == 1;
        a->parts = atoi(field(rest));
        return NOTHING;
      }
      case 'W':
        if (Asking *a = find(field(rest)); a && a->id[0]) set(a->why, rest);
        return NOTHING;
      case 'Q':
        if (Asking *a = find(field(rest)); a && a->id[0]) {
          if (atoi(field(rest)) != a->got) return NOTHING;  // a part is missing: it never gets ready, and stays on the computer
          if (!add(a->text, rest)) a->whole = false;
          a->got++;
          if (!a->ready()) return NOTHING;
          relay(*a);
          return ASKS;
        }
        return NOTHING;
      case 'G': {
        const char *id = field(rest);
        if (strcmp(id, agent)) clearText(), sessionCount = 0;  // another one than before
        set(agent, id), set(name, field(rest));
        color = strtoul(field(rest), nullptr, 16);
        return AGENT;
      }
      case 'L':
        comingCount = 0;
        return NOTHING;
      case 'I': {
        if (atoi(field(rest)) != comingCount || comingCount >= SESSIONS) return NOTHING;
        Session &s = coming[comingCount];
        set(s.id, field(rest));
        s.state = atoi(field(rest)), s.context = atoi(field(rest)), s.cents = atoi(field(rest));
        s.canStop = atoi(field(rest)) == 1;
        set(s.model, field(rest)), set(s.name, rest);
        comingCount++;
        return NOTHING;
      }
      case 'J':
        for (int i = 0; i < comingCount; i++) sessions[i] = coming[i];
        sessionCount = comingCount;
        return LIST;
      case 'H':
        if (strcmp(field(rest), history.key)) return NOTHING;
        if (!atoi(field(rest))) history.coming[0] = 0;
        add(history.coming, rest);
        return NOTHING;
      case 'V':
        if (strcmp(field(rest), history.key)) return NOTHING;
        memcpy(history.text, history.coming, sizeof history.text);
        history.lay();
        history.here = true;
        return HISTORY;
      case 'N':
        if (strcmp(field(rest), history.key)) return NOTHING;
        set(history.note, rest);
        return NOTE;
      case 'Z':  // the service stopped
        offline();
        return STATE;
      case 'O':
        forget(field(rest));
        return ASKS;
    }
    return NOTHING;
  }

 private:
  struct Busy { char id[9] = ""; uint32_t since = 0; };
  Busy busy[SESSIONS];
  template <size_t N> static bool add(char (&to)[N], const char *more) {
    const size_t n = strlen(to), m = strlen(more);
    snprintf(to + n, N - n, "%s", more);
    return n + m < N;
  }
  template <size_t N> static void set(char (&to)[N], const char *from) { snprintf(to, N, "%s", from); }
  static char *field(char *&rest) {
    char *start = rest, *tab = strchr(rest, '\t');
    if (tab) *tab = 0, rest = tab + 1;
    else rest += strlen(rest);
    return start;
  }
  Asking *find(const char *id) {
    for (Asking &a : asked)
      if (!strcmp(a.id, id)) return &a;
    return nullptr;
  }
  void lay() {
    lineCount = Ui::wrap(kSmall, heard, Ui::READ_WIDTH, lines, LINES, 1);
    if (lineCount && answer[0] && lineCount < LINES) lines[lineCount++] = {"", 0, 0, true};
    lineCount += Ui::wrap(kSmall, answer, Ui::READ_WIDTH, lines + lineCount, LINES - lineCount, 0);
  }
  static void relay(Asking &a) {  // also after it moved: the lines point into its text
    a.lineCount = a.id[0] ? Ui::wrap(kTiny, a.text, Ui::ASK_WIDTH, a.lines, Asking::LINES, 0) : 0;
    if (a.lineCount == Asking::LINES) a.whole = false;  // perhaps not all of it
  }
};
