# Working on taildex

For everyone who works in this repository, people and AI agents alike.
`CLAUDE.md` is one line pointing here. What is planned and in what order is
[docs/design.md](docs/design.md); this file is the rules that hold throughout.

## What may go in

- **Only what was written for this project.** No code, comments, test data or
  documents copied or adapted from any other codebase, whoever owns it.
- **No recorded logs, and nothing that names a real product, device, host or
  person.** Test and benchmark input comes from `taildex-loggen`. A new shape
  is described in the abstract; it is never fitted to a log somebody recorded.
- **What a format is tested against comes from its logger, not from us.** A
  line in a format's table was written by the real logger running made-up
  messages, and the file says which logger and which version. A line
  `taildex-loggen` wrote proves nothing about a format: both were written from
  the same beliefs.
- **GPL-licensed log viewers are not read to write this.** taildex is
  Apache-2.0 and its designs are worked out here.
- A third-party dependency is a decision for the owner, not a convenience.

## What is the owner's call

Whether the repository is public, when a version is tagged or released, and
which account or organization it lives under. Do none of these unasked.

## Commits

- This repository's own git identity, set with `git config --local`. Never
  `--global`.
- No `Co-Authored-By` and no generated-with line, in commits or pull requests.
- History is public history, even while the repository is private: nothing is
  committed on the assumption that it can be removed later.

## The layers

- **core** (`include/taildex/`, `src/`): C++17 and the standard library, and
  nothing else. No Qt, no thread, no clock read, no sleep, nothing printed.
  Bytes come in through one seam; errors go out as values.
- **`include/taildex/` is the installed interface**, and a header there is a
  promise. It includes nothing from `src/` and shows nothing of what a
  session or a view is made of. Everything in it is in `namespace taildex`;
  what lives under `src/` (the line index, the timeline, the cleaning of
  text) is in a namespace of its own under that, is no promise, and is
  reached by tests and benchmarks through a private include path.
- **A change to the interface is a change to what is promised.** It changes
  `docs/design.md` in the same commit. What crosses a wire (`exchange.h`,
  and the enumerations it names) changes only with the protocol number.
- **`synth/`**: synthetic logs for tests, benchmarks and `taildex-loggen`.
  Not part of the library and never installed.
- **`tests/support/`**: what the tests and the fuzz targets share. The index
  is held against its text by `index_script`, and a change to what the index
  promises changes that check in the same commit.
- **Qt adapter** (`qt/`): its own build target, off by default
  (`-DTAILDEX_BUILD_QT=ON`), QtCore only. It starts no thread; its tick is a
  timer on the caller's thread. Its tests are in `tests/qt/`, built with
  `-DTAILDEX_BUILD_QT_TESTS=ON`, and run the model under Qt's own checker of
  item models. Nothing outside `qt/`, `tests/qt/` and `examples/` may use Qt.
- **`examples/`**: programs to read and copy from, written as an outsider
  writes them: their own namespace, `taildex::` spelt out. `examples/core`,
  `examples/matcher` (which needs RE2) and `examples/page` are projects of
  their own, built against an installed
  taildex by `scripts/check-consumer.sh`, and the README shows their code;
  `examples/logview` (`-DTAILDEX_BUILD_EXAMPLES=ON`) is a fuller page built
  in the tree. Qt Quick is used here and nowhere else. An example is not a
  product and grows no features of its own; what it needs that a user would
  need too belongs in the library.
- **The README's code is the examples' code.** A block of code in the README
  is marked with the file it is from, and `scripts/check-readme.sh` (a test)
  fails when the two differ. Change the file, then the README.
- **A change to anything that is drawn is looked at.** Run the example on a
  screen, real or virtual, and look at what it draws; the tests of a model
  cannot see rows drawn in the wrong place.
- **Names in the adapter**: what Qt or QML calls by name (overrides, signals,
  properties, role names) is named as Qt names things, `camelCase`. Everything
  else there follows the rules under Code.
- Tests, tools and benchmarks build only when taildex is the top-level
  project. `scripts/check-consumer.sh` holds that, and holds both ways of
  using the library from another project: every installed header compiles
  by itself, and the examples build and run. With `qt` as its second
  argument it does the same for the adapter.

## Code

- Google naming: `PascalCase` functions and types, `snake_case` variables,
  `member_`, `kConstant`.
- Includes in groups with a blank line between: the matching header, C system,
  C++ standard, third-party, this project.
- No boolean parameters, no out-parameters, `enum class` with no `default:`,
  errors as values across a module's interface.
- A function body is paragraphs: a blank line between logical steps.
- Tests go through the public interface and are arrange, act, assert.
- **The same input gives the same bytes on every compiler.** In the generator,
  every random draw is its own statement: two draws in one expression run in
  an order the compiler picks.
- A plain dash, never an em dash.

## Building

```sh
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
cmake --preset ci  && cmake --build --preset ci  && ctest --preset ci
scripts/check-consumer.sh build/ci
```

With Qt (the adapter's tests, the examples, and the adapter from outside):

```sh
cmake -S . -B build/qt -DTAILDEX_SANITIZE=address,undefined -DTAILDEX_BUILD_QT_TESTS=ON -DTAILDEX_BUILD_EXAMPLES=ON
cmake --build build/qt && build/qt/tests/qt/taildex_qt_tests && ctest --test-dir build/qt -R example
cmake --preset install -DTAILDEX_BUILD_QT=ON && cmake --build --preset install
scripts/check-consumer.sh build/install qt
```

`dev` is Debug with AddressSanitizer and UBSan; `ci` is Release. Warnings are
errors. The fuzz targets need Clang (`-DTAILDEX_BUILD_FUZZ=ON`, see
`fuzz/CMakeLists.txt`) and run in CI.

A test that guards a rule is shown to fail first: break the rule in the code,
watch the test go red, put the code back.

A change that alters behaviour changes `docs/design.md` and the README in the
same commit.
