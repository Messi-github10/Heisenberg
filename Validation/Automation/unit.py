"""Run the tests registered by the selected CMake build."""

from pathlib import Path
import shutil
import subprocess
import xml.etree.ElementTree as ET


def summarize(xml, returncode):
    suite = ET.parse(xml).getroot()
    cases = suite.findall("testcase")
    if not cases:
        raise ValueError("CTest selected no tests. Check the build and --filter.")
    if int(suite.get("tests", -1)) != len(cases):
        raise ValueError("Incomplete CTest JUnit report")

    counts = dict(passed=0, failed=0, skipped=0, error=0)
    issues = []
    for case in cases:
        detail = case.find("skipped")
        reason = detail.get("message", "") if detail is not None else ""
        # CTest also uses <skipped> when a registered binary was never built.
        if case.find("error") is not None or reason == "Unable to find executable":
            status = "error"
        elif case.find("failure") is not None:
            status = "failed"
            reason = case.find("failure").get("message", "")
        elif detail is not None or case.get("status") == "disabled":
            status = "skipped"
        elif case.get("status") == "run":
            status = "passed"
        else:
            status = "error"
        counts[status] += 1
        if status != "passed":
            issues.append(dict(name=case.get("name"), status=status, reason=reason or case.get("status")))

    if counts["error"] or (returncode and not counts["failed"]) or counts["skipped"] == len(cases):
        status = "error"
    else:
        status = "failed" if counts["failed"] else "passed"
    result = dict(status=status, total=len(cases), counts=counts, issues=issues, exit_code=returncode)
    if status == "error":
        result["message"] = "CTest did not complete any tests or reported an execution error. See unit/ctest.log."
    return result


def run(build, cache, config, out, test_filter):
    ctest = cache.get("CMAKE_CTEST_COMMAND")
    if not ctest or not Path(ctest).is_file():
        ctest = shutil.which("ctest")
    if not ctest:
        raise FileNotFoundError("CTest missing from CMakeCache.txt and PATH")
    if not (build / "CTestTestfile.cmake").is_file():
        raise FileNotFoundError(f"No CTest project in {build}. Configure with BUILD_TESTING=ON.")
    if cache.get("CMAKE_PROJECT_NAME") == "Heisenberg" and not (build / "Validation/CTestTestfile.cmake").is_file():
        raise FileNotFoundError(f"Missing Validation test registration in {build}. Reconfigure and rebuild first.")

    out.mkdir()
    xml = out / "junit.xml"
    command = [ctest, "--test-dir", build, "--no-tests=error", "--output-on-failure",
               "--parallel", "1", "--timeout", "120", "--output-junit", xml]
    if config:
        command.extend(["-C", config])
    if test_filter:
        command.extend(["-R", test_filter])
    with (out / "ctest.log").open("wb") as log:
        process = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT)
    if not xml.is_file():
        raise ValueError(f"CTest exited with {process.returncode} without JUnit output. See unit/ctest.log.")
    result = summarize(xml, process.returncode)
    if test_filter:
        result["filter"] = test_filter
    return result
