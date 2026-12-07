# Lumora Workspace Rules

## Git Workflow (Branch + PR)
- Never commit or push changes directly to `main`.
- For every task, create a dedicated branch from `main` (e.g., `feat/<topic>`, `fix/<topic>`, `chore/<topic>`).
- Commit verified changes to the feature branch, push the branch to `origin`, and open a Pull Request targeting `main` via `gh pr create`.
- Before opening a PR or releasing, build the affected targets and run the relevant test suites (`lumora_tests` / `lumora_ui_tests`) unless the user explicitly asks to skip them.

## Releases & Versioning
- `CMakeLists.txt` `project(Lumora VERSION ...)` and release git tags (`vX.Y.Z`) must use matching 3-part SemVer (`MAJOR.MINOR.PATCH`).
- Pre-release tag suffixes may only match `alpha.*`, `beta.*`, or `rc.*` (required by `.github/workflows/release.yml` and `scripts/release/manifest.py`).
- Update `CHANGELOG.md` whenever bumping the version for a release.

## Scripting Architecture
- Gameplay scripting uses **Pluto** (`.pluto` / `.lua` scripts and `.pobj` PlutoObject data assets, powered by Lumora's vendored Pluto VM in `third_party/pluto` + built-in `Pluto` framework) and **Visual Scripting** (`.lgraph`) only.
- Do not reintroduce C++ gameplay script modules or a "Build Scripts" UI workflow.
