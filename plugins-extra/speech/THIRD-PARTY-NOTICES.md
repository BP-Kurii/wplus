# Third-party software in the speech plugin

The speech plugin is not part of w+. It contains:

- **whisper.cpp 1.9.6** with **ggml** (`third_party/whisper.cpp`, from
  https://github.com/ggml-org/whisper.cpp, tag v1.9.6; only `CMakeLists.txt`, `cmake/`,
  `include/`, `src/`, `ggml/`, `LICENSE`, `AUTHORS` were taken, unmodified).
  MIT License, Copyright (c) 2023-2026 The ggml authors. See `licenses/whisper.cpp-LICENSE.txt` (source: `third_party/whisper.cpp/LICENSE`).
- **miniaudio 0.11.26** (`third_party/miniaudio/miniaudio.h`, from
  https://github.com/mackron/miniaudio, tag 0.11.26, unmodified). Public domain or MIT No
  Attribution, by David Reid. See `licenses/miniaudio-LICENSE.txt` (source: `third_party/miniaudio/LICENSE`).
- `tests/data/jfk.wav`: the sample recording of whisper.cpp (`samples/jfk.wav`), a speech by
  John F. Kennedy (1961, public domain), used by `tst_speech`.

Downloaded at run time on the user's request (not shipped):

- Whisper models in the ggml format from https://huggingface.co/ggerganov/whisper.cpp
  (MIT License; OpenAI's Whisper models converted by the whisper.cpp project).
