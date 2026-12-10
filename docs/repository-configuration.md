# Repository Configuration & Release Safeguards

## Branch Protection (`main`)

Configure GitHub branch protection rules on `main`:

1. **Require a pull request before merging** (minimum 1 approving review, dismiss stale approvals).
2. **Require status checks to pass before merging** (strict up-to-date branch):
   - `Format & Tooling`
   - `Linux (debug)`
   - `Linux (release)`
   - `Linux (sanitizers)`
   - `Linux (tsan)`
   - `Linux (clang)`
   - `Linux (examples)`
   - `Linux (consume)`
   - `ARM Bare-Metal & QEMU`
   - `RTOS Simulation (FreeRTOS & ThreadX)`
   - `macOS (kqueue)`
   - `Windows (IOCP)`
3. **Do not allow force pushes or branch deletions**.
4. **Restrict runner execution**: All CI and release workflows execute on GitHub-hosted runners;
   untrusted PRs never run on private infrastructure.

## Automatic vs. Manual Release Eligibility

- **Direct pushes to `main`** run CI, but `tools/release_gate.py` rejects automatic release
  publication because no merged PR exists for the commit SHA.
- **Merged PRs targeting `main`** trigger `Release` only after `CI` succeeds on `main` for the
  exact merge commit SHA, `repository == Mrunmoy/aeolus`, semantic version matches `CMakeLists.txt`,
  and the tag does not already exist.
- **Manual release dispatch** (`workflow_dispatch` or `./tools/release.sh trigger`) requires
  explicit `publish_authorized=true` (`AEOLUS_RELEASE_PUBLISH=1`) and a green completed `push` CI
  run on `main` for the exact `release_sha`.
