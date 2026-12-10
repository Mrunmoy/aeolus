#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Unit tests for tools/release_gate.py."""

import unittest

from release_gate import ReleaseGateInput, evaluate_release_gate

VALID_SHA = "a" * 40
OTHER_SHA = "b" * 40


def make_valid_auto() -> ReleaseGateInput:
    return ReleaseGateInput(
        mode="auto",
        repository="Mrunmoy/aeolus",
        target_branch="main",
        release_sha=VALID_SHA,
        version="v0.1.0",
        cmake_version="0.1.0",
        ci_conclusion="success",
        ci_head_sha=VALID_SHA,
        ci_event="push",
        pr_merged=True,
        pr_base_ref="main",
        pr_merge_commit_sha=VALID_SHA,
        existing_tags=[],
        publish_authorized=True,
    )


class ReleaseGateTests(unittest.TestCase):
    def test_valid_auto_release_passes(self) -> None:
        ok, errs = evaluate_release_gate(make_valid_auto())
        self.assertTrue(ok, errs)

    def test_direct_push_rejected_for_auto_release(self) -> None:
        inp = make_valid_auto()
        inp.pr_merged = False
        ok, _ = evaluate_release_gate(inp)
        self.assertFalse(ok)

    def test_manual_dispatch_allows_non_pr_with_exact_ci_sha(self) -> None:
        inp = make_valid_auto()
        inp.mode = "manual"
        inp.pr_merged = False
        ok, errs = evaluate_release_gate(inp)
        self.assertTrue(ok, errs)

    def test_mismatched_ci_sha_rejected(self) -> None:
        inp = make_valid_auto()
        inp.ci_head_sha = OTHER_SHA
        ok, _ = evaluate_release_gate(inp)
        self.assertFalse(ok)

    def test_duplicate_tag_rejected(self) -> None:
        inp = make_valid_auto()
        inp.existing_tags = ["v0.1.0"]
        ok, _ = evaluate_release_gate(inp)
        self.assertFalse(ok)

    def test_wrong_repo_rejected(self) -> None:
        inp = make_valid_auto()
        inp.repository = "Other/aeolus"
        ok, _ = evaluate_release_gate(inp)
        self.assertFalse(ok)

    def test_unauthorized_publish_rejected(self) -> None:
        inp = make_valid_auto()
        inp.publish_authorized = False
        ok, _ = evaluate_release_gate(inp)
        self.assertFalse(ok)


if __name__ == "__main__":
    unittest.main()
