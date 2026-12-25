# Claude on the knob

A service on the PC (`host/knob_assistant.py` with Claude's part in `host/knob_claude.py`, Linux only for now) hears questions from the knob, writes them out with whisper.cpp on the PC
itself, and gives them to a Claude (Sonnet) that can look at, message and start your Claude Code sessions. It counts towards your Claude usage.

## Set up

1. Claude Code, logged in.
2. Speech recognition, in `~/.local/share/desk-knob/whisper` (leave out the Vulkan option without a graphics card that has it):

       git clone --depth 1 -b v1.9.5 https://github.com/ggml-org/whisper.cpp ~/.local/share/desk-knob/whisper/src
       cd ~/.local/share/desk-knob/whisper/src
       cmake -B build -DCMAKE_BUILD_TYPE=Release -DGGML_VULKAN=1 && cmake --build build -j --target whisper-cli
       models/download-ggml-model.sh small.en && mv models/ggml-small.en.bin ..

3. To hear the answers on a Bluetooth speaker (see the README), a voice in `~/.local/share/desk-knob/voice`. The PC itself makes the sound, with
   [Piper](https://github.com/OHF-Voice/piper1-gpl); any of its [voices](https://huggingface.co/rhasspy/piper-voices) will do, this one is in the public domain:

       mkdir -p ~/.local/share/desk-knob/voice && cd ~/.local/share/desk-knob/voice
       python3 -m venv env && env/bin/pip install piper-tts
       for f in en_US-ljspeech-medium.onnx en_US-ljspeech-medium.onnx.json; do
         curl -LO https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/ljspeech/medium/$f
       done

   **Settings > Speaker > Read answers** turns it off. Holding the button to talk cuts an answer short. Code is left out.
4. `./install.sh` starts the service (`knob-claude`).
5. In the Desk Knob app, choose Claude on the **Assistant** page: only then does it get a place in the knob's menu.
6. To get permission requests on the knob: `python3 ~/.local/share/desk-knob/knob_claude.py connect` adds a hook to
   `~/.claude/settings.json`; `disconnect` takes it out.
7. To let it start sessions in a folder, run `claude` there once yourself and say that you trust the folder. It starts them with normal
   permission prompts and Remote Control on.

## Use

- Hold the button, talk, let go. The ring or a finger scrolls the answer. Swipe back to clear it; the next question starts a new conversation.
- In a session, what you say is typed into it as if you did it at the PC. That works for background sessions and for those that run in tmux
  (`tmux` has to be installed). It is only typed into an empty prompt, never over a question or a line that was begun. Sessions in any other
  terminal, with Remote Control or not, can't be typed into: Claude passes it on, and they are told it comes from another session.
- A request shows the session, what it is for, and the exact command; a dot marks where a new line of the command starts. Allow works once
  the end has been on the screen. What is too long to show whole can only be denied on the knob. It can still be answered at the PC, and
  goes away on the knob when it is. With no knob connected, nothing changes.

## Away from the PC

With Tailscale on the PC, plug the knob in once: it is given the PC's Tailscale address and a key over the cable. Later, with Wi-Fi and
no USB, it joins your Tailscale network; the first time the Claude page shows an address to open to allow that. In Tailscale's admin console,
turn off key expiry for `desk-knob`, or it has to be allowed again when its key runs out. The service listens on the PC's Tailscale address
only, and the knob has to prove that it knows the key.
