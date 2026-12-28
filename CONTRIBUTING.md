# Contributing to Orbit

For bugs, describe what you did, what you expected and what happened. For
larger changes, discuss the problem in an issue before writing code. Follow
the [security policy](SECURITY.md) for anything sensitive.

## Submit a change

1. Start from the latest `main` on a separate branch in your fork or the
   project repository. Use `feat/`, `fix/`, `refactor/`, `docs/`, `release/`
   or `hotfix/` and a short description. Never push directly to `main`.
2. Keep each pull request focused on one fix or feature. Make small commits
   that work independently, for example `fix(display): show the selected
   card while the pointer stays over Home`.
3. Follow the [build instructions](README.md#build) and run the relevant
   [isolated checks](README.md#isolated-checks). Keep both the standalone C17
   build and the Rust build working. Add a regression test for a bug fix.
4. Push your branch and open a pull request against `main`. Link the issue
   if one exists. Include the commands you ran, results and any untested
   cases. Wait for review and applicable CI checks before a maintainer merges.

## Verify what people see

For an input change, try the gesture in an isolated Wayland session. Check
the result while the pointer is still over Orbit and again after it leaves
and returns. A test that calls a handler directly cannot verify event delivery.
Report physical mouse and touchpad checks separately.

For visual changes, show before and after with synthetic data. Check changed
labels in English and Vietnamese. Keep real notifications, clipboard contents,
account names, file paths and credentials out of examples, logs and images.
