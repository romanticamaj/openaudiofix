"""The combined runner is opt-in and cannot mistake a stale VST3 build for a pass."""
import os
import sys
from types import SimpleNamespace

import pytest

from tests import check_all


@pytest.fixture
def runner(tmp_path, monkeypatch):
    monkeypatch.setattr(check_all, "ROOT", tmp_path)
    monkeypatch.setattr(check_all, "WEB", tmp_path / "web")
    monkeypatch.setenv("AFIX_NATIVE_PRESET_TOOL", "external-tool")
    calls = []

    def run(*args, fail=None):
        def invoke(cmd, *, cwd, env):
            calls.append((cmd, cwd, env.copy()))
            if fail and cmd[:len(fail)] == fail:
                return SimpleNamespace(returncode=1)
            return SimpleNamespace(returncode=0)
        monkeypatch.setattr(check_all.subprocess, "run", invoke)
        return check_all.main(args), calls

    return run


def test_existing_checks_need_no_native_toolchain(runner):
    result, calls = runner()
    assert result == 0 and len(calls) == 5
    assert not any(cmd[0] in ("cmake", "ctest") for cmd, _, _ in calls)
    assert calls[-2][2]["AFIX_NATIVE_PRESET_TOOL"] == "external-tool"
    assert "not slow" in calls[-1][0][-2]


def make_tool(root, config):
    name = "afix_editor_snapshot" + (".exe" if os.name == "nt" else "")
    tool = root / "build/native/native/tests" / config / name
    tool.parent.mkdir(parents=True)
    tool.touch()
    return tool


@pytest.mark.parametrize("config", ["Release", ""])
def test_native_checks_use_the_compiled_codec_in_the_browser(runner, tmp_path, config):
    tool = make_tool(tmp_path, config)
    result, calls = runner("--native", "--full")
    assert result == 0
    cmake = [cmd for cmd, cwd, _ in calls if cmd[0] in ("cmake", "ctest") and cwd == tmp_path]
    assert cmake == [["cmake", "--preset", "native", f"-DAFIX_TEST_PYTHON:FILEPATH={sys.executable}"],
                     ["cmake", "--build", "--preset", "native"], ["ctest", "--preset", "native"]]
    browser = next(env for cmd, _, env in calls if cmd[1] == "playwright")
    assert browser["AFIX_NATIVE_PRESET_TOOL"] == str(tool)
    assert calls[-1][0][-2] == "not private and not docker"


@pytest.mark.parametrize("failure", [["cmake", "--preset"], ["cmake", "--build"], ["ctest"], None])
def test_failed_native_or_missing_tool_still_runs_app_and_fails_overall(runner, tmp_path, failure):
    if failure is not None:
        make_tool(tmp_path, "Release")
    result, calls = runner("--native", fail=failure)
    assert result == 1
    assert any(cmd[1] == "playwright" and "AFIX_NATIVE_PRESET_TOOL" not in env for cmd, _, env in calls)
    if failure and failure[0] == "cmake":
        assert all(cmd[0] != "ctest" for cmd, _, _ in calls)
    assert "pytest" in calls[-1][0]
