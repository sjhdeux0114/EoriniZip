"""Report changed vendored upstreams; never silently replace patched codecs."""
import hashlib
import json
import os
import pathlib
import re
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
REPOS = {"unalz": "alkegi/unalz", "unegg": "alkegi/unegg",
         "easycrab": "kjy00302/easycrab", "zpaq": "zpaq/zpaq"}
ISSUE_TITLE = "Upstream dependency updates available"


def github_request(url, token=None, method="GET", payload=None):
    headers = {
        "User-Agent": "EoriniZip-maintenance",
        "Accept": "application/vnd.github+json",
    }
    if token:
        headers["Authorization"] = "Bearer " + token
    data = None
    if payload is not None:
        headers["Content-Type"] = "application/json"
        data = json.dumps(payload).encode("utf-8")
    request = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(request, timeout=30) as response:
        body = response.read()
        return json.loads(body) if body else None


def check_7zip(token):
    workflow = (ROOT / ".github" / "workflows" / "windows-package.yml").read_text(encoding="utf-8")
    match = re.search(r"ip7z/7zip/releases/download/([0-9.]+)/", workflow)
    if not match:
        return None
    pinned = match.group(1)
    latest_data = github_request("https://api.github.com/repos/ip7z/7zip/releases/latest", token=token)
    latest = (latest_data.get("tag_name") or "").strip()
    return {
        "name": "7-zip",
        "repo": "ip7z/7zip",
        "pinned": pinned,
        "latest": latest,
        "status": "CURRENT" if latest == pinned else "REVIEW REQUIRED",
        "compare_url": f"https://github.com/ip7z/7zip/releases/tag/{latest}",
    }


def make_fingerprint(outdated):
    raw = "\n".join(sorted(f"{item['name']}:{item['pinned']}->{item['latest']}" for item in outdated))
    return hashlib.sha256(raw.encode("utf-8")).hexdigest()[:16]


def build_issue_body(results, fingerprint):
    rows = [
        "| Dependency | Pinned | Latest | Status |",
        "| --- | --- | --- | --- |",
    ]
    for item in results:
        status = "REVIEW REQUIRED" if item["status"] != "CURRENT" else "CURRENT"
        link = f"[diff/release]({item['compare_url']})" if item.get("compare_url") else ""
        status_cell = f"{status} ({link})" if (status != "CURRENT" and link) else status
        rows.append(
            f"| `{item['name']}` (`{item['repo']}`) | `{item['pinned']}` | `{item['latest']}` | {status_cell} |"
        )
    return "\n".join([
        "New upstream commits or releases were detected by the weekly dependency check.",
        "",
        *rows,
        "",
        "> This issue is updated automatically only when a new upstream commit or release appears, "
        "to avoid duplicate email notifications.",
        "",
        f"<!-- upstream-fingerprint:{fingerprint} -->",
    ])


def notify_issue(results, outdated, token, repository):
    issues_url = f"https://api.github.com/repos/{repository}/issues"
    open_issues = github_request(f"{issues_url}?state=open&per_page=100", token=token)
    existing = next(
        (issue for issue in open_issues if "pull_request" not in issue and issue.get("title") == ISSUE_TITLE),
        None,
    )

    if not outdated:
        if existing:
            number = existing["number"]
            github_request(
                f"{issues_url}/{number}/comments",
                token=token,
                method="POST",
                payload={"body": "All tracked upstreams are now current. Closing this issue."},
            )
            github_request(
                f"{issues_url}/{number}",
                token=token,
                method="PATCH",
                payload={"state": "closed"},
            )
            print(f"Closed issue #{number}: all tracked upstreams are current.")
        return

    fingerprint = make_fingerprint(outdated)
    marker = f"<!-- upstream-fingerprint:{fingerprint} -->"
    body = build_issue_body(results, fingerprint)

    if existing is None:
        created = github_request(
            issues_url,
            token=token,
            method="POST",
            payload={"title": ISSUE_TITLE, "body": body},
        )
        print(f"Created issue #{created['number']} for upstream updates ({fingerprint}).")
        return

    existing_body = existing.get("body") or ""
    if marker in existing_body:
        print(f"Issue #{existing['number']} already up to date ({fingerprint}); skipping notification.")
        return

    number = existing["number"]
    github_request(
        f"{issues_url}/{number}",
        token=token,
        method="PATCH",
        payload={"body": body},
    )
    comment_lines = ["New upstream update(s) detected:", ""]
    for item in outdated:
        comment_lines.append(
            f"- `{item['name']}`: `{item['pinned']}` -> `{item['latest']}` ({item['compare_url']})"
        )
    comment_lines.append("")
    comment_lines.append(marker)
    github_request(
        f"{issues_url}/{number}/comments",
        token=token,
        method="POST",
        payload={"body": "\n".join(comment_lines)},
    )
    print(f"Updated issue #{number} and posted comment for upstream updates ({fingerprint}).")


def main():
    fail_on_change = "--fail-on-change" in sys.argv[1:]
    should_notify = "--notify-issue" in sys.argv[1:]
    in_actions = os.environ.get("GITHUB_ACTIONS") == "true"
    token = os.environ.get("GITHUB_TOKEN")

    results = []
    for name, repo in REPOS.items():
        pinned = (ROOT / "third_party" / name / "UPSTREAM_COMMIT").read_text(encoding="utf-8").strip()
        latest = github_request(
            f"https://api.github.com/repos/{repo}/commits?per_page=1",
            token=token,
        )[0]["sha"]
        status = "CURRENT" if latest == pinned else "REVIEW REQUIRED"
        results.append({
            "name": name,
            "repo": repo,
            "pinned": pinned,
            "latest": latest,
            "status": status,
            "compare_url": f"https://github.com/{repo}/compare/{pinned}...{latest}",
        })

    seven_zip = check_7zip(token)
    if seven_zip:
        results.append(seven_zip)

    outdated = [item for item in results if item["status"] != "CURRENT"]
    lines = ["## Native codec & tool upstream review"]
    for item in results:
        line = f"{item['name']}: {item['status']} (pinned {item['pinned']}, latest {item['latest']})"
        print(line)
        if item["status"] != "CURRENT" and in_actions:
            print(f"::warning title=Upstream update ({item['name']})::{line}")
        lines.append("- " + line)

    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write("\n".join(lines) + "\n")

    if should_notify:
        repository = os.environ.get("GITHUB_REPOSITORY")
        if token and repository:
            notify_issue(results, outdated, token, repository)
        else:
            print("Skipping issue notification: GITHUB_TOKEN or GITHUB_REPOSITORY is not set.")

    raise SystemExit(1 if (outdated and fail_on_change) else 0)


if __name__ == "__main__":
    main()
