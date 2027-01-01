# Source integration notes

The full C++ main translation unit and original CMake baseline were reconstructed from the first supplied implementation note. The later note supersedes the earlier `logic.h`, `debug_telemetry.h`, and `src/web/lite-main.js`, and supplies the final `WebResourceRequested` replacement and additional tests.

`src/cookie_import.h`, the Win32 resource files, README, build script, and GitHub Actions workflow are included to complete files referenced by the supplied CMake/main source. The original upstream repository archive was not included in this conversation, so this package should be treated as a reconstructed source bundle rather than a byte-for-byte update of an unseen repository.

Later update: `src/debug_telemetry.h` was removed. Recording now lives in `src/capture.h`, `src/recorder.h`, `src/report.h` and `src/web/recorder.js`.
