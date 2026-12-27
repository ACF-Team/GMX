"""Hides comments and issues that tell people to run a command or a download. The text goes, its edit history stays."""
import json
import os
import re
import sys
import urllib.request

TRUSTED = {"OWNER", "MEMBER", "COLLABORATOR", "CONTRIBUTOR"}

# any one is enough
RUNS_CODE = [
    r"\b(iex|invoke-expression)\b",
    r"\bdownload(string|file|data)\s*\(",
    r"\b(iwr|irm|invoke-webrequest|invoke-restmethod|start-bitstransfer)\b",
    r"\bpowershell(\.exe)?\b[^\n]*\s-(e|ec|enc|encodedcommand|w|windowstyle)\b",
    r"\bfrombase64string\b",
    r"\b(mshta|bitsadmin|certutil)\b[^\n]*https?:",
    r"\b(curl|wget)\b[^\n|]*\|\s*(sudo\s+)?(ba|z)?sh\b",
    r"\b(add|set)-mppreference\b",
]

# two of these
SUSPICIOUS = [
    r"\b(open|launch|start|run)\b[^\n]{0,30}\b(powershell|terminal|command prompt|cmd)\b|\bwin(dows)?( key)?\s*\+\s*[rx]\b",
    r"\b(paste|run|execute|enter)\b[^\n]{0,20}\b(this|these|the following|command)\b",
    r"```\s*(powershell|pwsh|ps1|cmd|bat|batch|shell|bash|sh)\b",
    r"\b(mediafire|mega\.nz|gofile|pixeldrain|anonfiles|dropbox|transfer\.sh|drive\.google|bit\.ly|tinyurl|cutt\.ly|t\.me)\b",
    r"https?://(?!github\.com/(acf-team|user-attachments)/)\S+\.(exe|msi|zip|rar|7z|ps1|bat|cmd|scr|vbs)\b",
]


def is_spam(text):
    text = text or ""
    found = lambda patterns: sum(bool(re.search(p, text, re.IGNORECASE)) for p in patterns)
    return found(RUNS_CODE) > 0 or found(SUSPICIOUS) >= 2


def call(url, method, body):
    request = urllib.request.Request(url, json.dumps(body).encode(), method=method, headers={
        "Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(request, timeout=30) as response:
        answer = json.load(response)
    if "errors" in answer:
        sys.exit(f"GitHub said no: {answer['errors']}")


def main():
    with open(os.environ["GITHUB_EVENT_PATH"], encoding="utf-8") as file:
        event = json.load(file)
    comment = event.get("comment")
    post = comment or event["issue"]
    if post["author_association"] in TRUSTED or post["user"]["type"] == "Bot":
        return
    if not is_spam(post.get("body")) and (comment or not is_spam(post.get("title"))):
        return
    print(f"::warning::Hid a post by {post['user']['login']}: {post['html_url']}")
    removed = {"body": "*Removed automatically: it told people to run a command or a download.*"}
    if comment:
        call(post["url"], "PATCH", removed)
        call("https://api.github.com/graphql", "POST", {
            "query": "mutation($id: ID!) { minimizeComment(input: {subjectId: $id, classifier: SPAM}) { clientMutationId } }",
            "variables": {"id": post["node_id"]}})
    else:
        call(post["url"], "PATCH", removed | {"state": "closed", "state_reason": "not_planned"})


if __name__ == "__main__":
    main()
