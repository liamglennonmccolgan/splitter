# Splitter: notes for coding assistants

Read `docs/ARCHITECTURE.md` before making structural changes; it records the
decisions, module order, and conventions. Update it when you change one.

## Commands

```sh
cmake --preset debug && cmake --build --preset debug   # configure + build
ctest --preset debug                                    # run all tests
./build/debug/apps/sandbox/splitter_sandbox --headless --frames 60   # smoke test
```

CI uses the `ci` preset, which turns warnings into errors. Build with it before pushing.

## Rules

- C++20. Follow `.clang-format`. Keep the warning set in `cmake/CompilerWarnings.cmake` clean.
- Add new engine source files to `engine/CMakeLists.txt` and tests to `tests/CMakeLists.txt`.
- Pin every new dependency to an exact tag in `cmake/Dependencies.cmake`, and note why in ARCHITECTURE.md.
- Public headers (`engine/include/`) must not include SDL or other third-party headers.
- New features need a doctest test that runs headless.
- Prefer plain-text data (JSON) over binary formats for anything a person or tool may edit.
