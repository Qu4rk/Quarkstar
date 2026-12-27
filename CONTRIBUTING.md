# Contributing to Quarkstar

Contributions are welcome — fixes, tests, runtime shims, tooling improvements, documentation, and well-scoped experiments.

Quarkstar is a clean-room project. Before writing code or opening a pull request, read the non-negotiable rules in [AGENTS.md](AGENTS.md#0-rule-zero--clean-room--evidence-rules-non-negotiable) and the details in [docs/dev/CLEAN_ROOM.md](docs/dev/CLEAN_ROOM.md).

## Ground rules

- **Never commit game IP or game-derived material.** No IPA files, `Payload` bundles, `.g4` archives, extracted assets, binary dumps, decompiler projects, generated lifted output, game screenshots/captures, or long proprietary logs.
- **Keep real inputs local.** Put authorized local inputs and generated builds under ignored directories such as `local_inputs/`, `local_run/`, or `build/`.
- **Use synthetic fixtures in tests.** Hand-built Mach-O files, synthetic shaders/textures/audio, and fake guest code are fine.
- **Do not implement DRM circumvention.** Only already-unencrypted (`cryptid == 0`) inputs are supported.
- **Evidence over guesses.** State what was verified and how; label hypotheses clearly. Do not invent addresses, offsets, formats, or API behavior.

## Workflow: fork, branch, pull request

External contributors do not have direct write access to `Qu4rk/Quarkstar`, so the standard GitHub flow is:

1. **Fork** the repository on GitHub (or use your existing fork).
2. **Clone your fork** and create a topic branch from the latest `main`:

   ```bash
   git clone https://github.com/<your-username>/Quarkstar.git
   cd Quarkstar
   git remote add upstream https://github.com/Qu4rk/Quarkstar.git
   git fetch upstream
   git switch -c feat/<short-topic> upstream/main
   ```

3. **Make your change** and run the checks relevant to it. The full local CI is:

   ```bash
   python3 scripts/run_ci.py
   ```

   Enable the tracked clean-room pre-commit hook once per clone:

   ```bash
   git config core.hooksPath .githooks
   ```

   If a check cannot be run locally, say so in the pull request and explain why.

4. **Commit and push** to your fork:

   ```bash
   git add <changed files>
   git commit -m "feat: <short description>"
   git push -u origin feat/<short-topic>
   ```

5. **Open a pull request** against `Qu4rk/Quarkstar:main` and fill in the pull request template. Draft pull requests are welcome for early feedback or work in progress.

If you have been given collaborator write access, you can push your topic branch directly to `Qu4rk/Quarkstar` and open the pull request from there. Do not push directly to `main`; all changes go through a pull request.

### Branch naming

Use a short, descriptive branch name based on the type of change:

- `feat/<topic>` — new capability or incremental progress
- `fix/<topic>` — bug fix
- `test/<topic>` — tests and fixtures
- `docs/<topic>` — documentation only
- `refactor/<topic>` — internal restructuring without behavior change

### Commit tips

- Keep commits focused and buildable where practical.
- Explain the "why" and the evidence in commit messages and the pull request.
- Do not mix unrelated formatting or cleanup into a feature branch.

## Review and merge process

- `main` is protected: changes land through pull requests, not direct pushes (repository administrators can bypass this for repository maintenance).
- At least **one approving review from a maintainer** is required before merge.
- New commits dismiss stale approvals; please re-request review when feedback has been addressed.
- Review conversations must be resolved before merge.
- `main` cannot be force-pushed or deleted; contributors should work on topic branches (or forks) and keep `main` clean.
- Pull requests may be merged once the reviewer is satisfied and checks pass. Partial or experimental progress can be merged when it is safe, clearly described, and moves the project forward; describe any known limitations in the PR.
- After merge, delete your topic branch (or let GitHub remove the branch automatically where enabled).

## What makes a good pull request

- A clear summary of what changed and why.
- The exact commands/tests you ran and their results (or an explicit note about what you could not run).
- Confirmation that the clean-room rules were followed.
- Known risks, blockers, and follow-up work.
- Small, reviewable pull requests are easier to evaluate than large mixed changes.

## Reporting bugs and proposing work

Open a GitHub issue with:

- What you expected and what happened.
- Steps to reproduce (synthetic fixtures preferred).
- Relevant logs or output that contain no game IP or proprietary data.
- The commit or branch you tested.

For larger design changes, open an issue or draft pull request first so the approach can be discussed before a large implementation lands.
