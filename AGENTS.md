# Repository Guidelines

## Project structure

Follow the audio path from `src/audio/` through `src/local/` or `src/cloud/` to the caption reducer in `src/core/`. Desktop wiring lives in `src/desktop/`, the overlay and settings in `src/desktop/qml/`, and Japanese lookup in `src/lexicon/`. See the [runtime architecture](docs/README.md) for ownership and session rules and the [user guide](README.md) for visible behavior.

## Build, test, and run

Configure the `win-x64` preset in an x64 Visual Studio 2022 developer shell with Qt 6.8.3. After configuration, use `cmake --build --preset win-debug` and `ctest --preset win-debug -LE '^package$'` during development. Dependency paths, Release installation and package checks are in the [Windows build guide](docs/verification/windows-x64/README.md).

## Coding style

Use C++20 and four-space indentation in C++ and QML. Use PascalCase for types and their files (`CaptionReducer.h`) and lower camelCase for methods (`beginRun`). Private members commonly end in an underscore (`history_`). Preserve the original bytes of `resources/vocabulary.csv` when editing nearby assets.

## Testing guidelines

Add regression cases to the corresponding module under `tests/`. Register them in CMake with a dotted name such as `core.caption.out_of_order_finals` and a CTest label. Use `ctest --preset win-debug -L core` for caption tests. Use Qt Test for UI interactions and the replay fixtures in `tests/integration/` for scenarios spanning multiple modules.

## Commits and pull requests

Use short, imperative commit subjects, as in `Implement Japanese caption word lookup`. In pull requests, describe the behavior change, link the relevant issue if available, and list the test commands run. Include a screenshot for visible overlay or settings changes.
