#!/usr/bin/env python3
"""A stdio Codex App Server stand-in for FastChat's core tests."""
import json
import os
import sys


def send(message):
    print(json.dumps(message), flush=True)


def reply(request, result):
    send({"id": request["id"], "result": result})


def read():
    line = sys.stdin.readline()
    return json.loads(line) if line else None


if sys.argv[1:] == ["--version"]:
    print("codex-cli test")
    sys.exit(0)
assert sys.argv[1:] == ["app-server"], sys.argv
thread_id = "thread-1"
number = 0
session_grant = False
resumed = False
forked = False
limits = {"limitId": "codex", "primary": {"usedPercent": 25, "windowDurationMins": 300},
          "secondary": {"usedPercent": 40, "windowDurationMins": 10080}}

while request := read():
    method = request["method"]
    params = request.get("params", {})
    if method == "initialize":
        assert params["capabilities"]["experimentalApi"]
        reply(request, {})
    elif method == "initialized":
        pass
    elif method == "account/read":
        reply(request, {"account": {"type": "chatgpt", "planType": "plus"}})
    elif method == "windowsSandbox/readiness":
        reply(request, {"status": "updateRequired"})
    elif method == "windowsSandbox/setupStart":
        assert params["mode"] == "elevated" and os.path.isabs(params["cwd"])
        reply(request, {"started": True})
        send({"method": "windowsSandbox/setupCompleted", "params": {"mode": "elevated", "success": True}})
    elif method == "account/rateLimits/read":
        reply(request, {"rateLimits": limits, "rateLimitsByLimitId": {"codex": limits}})
    elif method == "thread/turns/list":
        assert params["threadId"] == "earlier-thread" and params["itemsView"] == "full"
        reply(request, {"data": [{"items": [
            {"type": "userMessage", "content": [{"type": "text", "text": "Earlier question"}]},
            {"type": "agentMessage", "text": "Earlier answer"}]}]})
    elif method == "project/list":
        reply(request, {"data": [{"roots": [{"path": os.path.abspath("saved-workspace")},
                                          {"path": os.path.abspath("other-workspace")}]}]})
    elif method == "thread/list":
        assert params["currentAccountOnly"]
        if "cwd" in params:
            assert os.path.normcase(params["cwd"]) == os.path.normcase(os.getcwd())
            reply(request, {"data": [{"id": "earlier-thread", "name": "Earlier project work"}]})
        elif params.get("cursor") == "next":
            reply(request, {"data": [{"id": "other-thread", "name": "Another project",
                                      "cwd": os.path.abspath("other-workspace")}]})
        else:
            reply(request, {"data": [{"id": "earlier-thread", "name": "Earlier project work"}],
                            "nextCursor": "next"})
    elif method in ("thread/start", "thread/resume", "thread/fork"):
        resumed = method == "thread/resume"
        forked = method == "thread/fork"
        if forked:
            assert params["threadId"] == "earlier-thread"
            thread_id = "forked-thread"
        else:
            thread_id = params.get("threadId", thread_id)
        reply(request, {"thread": {"id": thread_id}, "model": "test-model"})
    elif method == "turn/start":
        assert params["threadId"] == thread_id
        number += 1
        turn_id = f"turn-{number}"

        def event(method, **fields):
            send({"method": method, "params": {"threadId": thread_id, "turnId": turn_id, **fields}})

        def ask(method, **fields):
            send({"id": f"approval-{number}", "method": method,
                  "params": {"threadId": thread_id, "turnId": turn_id, **fields}})
            answer = read()
            assert answer["id"] == f"approval-{number}", answer
            return answer["result"]

        turn = {"id": turn_id, "status": "inProgress"}
        reply(request, {"turn": turn})
        event("turn/started", turn=turn)
        send({"method": "account/rateLimits/updated", "params": {"rateLimits": limits}})
        input_items = params["input"]
        prompt = "\n".join(item["text"] for item in input_items if item["type"] == "text")
        images = [item["path"] for item in input_items if item["type"] == "localImage"]
        sandbox = params["sandboxPolicy"]
        workspace = sandbox["type"] == "workspaceWrite"
        assert workspace or sandbox["type"] == "readOnly", sandbox
        reasoning = "sandbox=" + ("workspace-write" if workspace else "read-only")
        if sandbox["networkAccess"]:
            reasoning += " +network"
        item = {"id": "reasoning", "type": "reasoning", "summary": [reasoning]}
        event("item/completed", item=item)

        if "run" in prompt:
            item = {"id": "command", "type": "commandExecution", "command": "dir /b", "status": "inProgress"}
            event("item/started", item=item)
            command_allowed = True
            if params["approvalPolicy"] == "on-request":
                approval = ask("item/commandExecution/requestApproval", itemId="command",
                               cwd=params["cwd"], availableDecisions=["accept", "decline"])
                command_allowed = approval["decision"] == "accept"
            if command_allowed:
                item.update(aggregatedOutput="main.cpp\n", exitCode=0, status="completed")
            else:
                item.update(status="declined")
            event("item/completed", item=item)

            item = {"id": "patch", "type": "fileChange", "status": "inProgress",
                    "changes": [{"path": "src/main.cpp", "kind": {"type": "update"}}]}
            if "file approval" in prompt:
                event("item/started", item=item)
                approval = ask("item/fileChange/requestApproval", itemId="patch", reason="Need to patch the file")
                item["status"] = "completed" if approval["decision"] == "accept" else "declined"
            else:
                item["status"] = "completed"
            event("item/completed", item=item)

        text = "All done."
        if "draft a plan" in prompt:
            assert sandbox["type"] == "readOnly"
            assert params["approvalPolicy"] == "never"
            assert params["collaborationMode"]["mode"] == "plan"
            event("item/completed", item={"id": "plan", "type": "plan", "text": "1. Inspect the workspace."})
        if "Implement the approved plan." in prompt:
            assert sandbox["type"] == "workspaceWrite"
            assert params["approvalPolicy"] == "on-request"
            assert params["collaborationMode"]["mode"] == "default"
            assert resumed
            text += " Started the approved plan."
        if "Explain the checks first." in prompt:
            assert sandbox["type"] == "readOnly"
            assert params["collaborationMode"]["mode"] == "plan"
            text += " Kept planning."
        if "clarification test" in prompt:
            response = ask("item/tool/requestUserInput", questions=[
                {"id": "choice", "header": "Choice", "question": "Which workspace?",
                 "options": [{"label": "Main", "description": "Use the main workspace"}]}])
            if response["answers"]:
                assert response["answers"]["choice"]["answers"] == ["Main"]
                text += " Got the answer."
            else:
                text += " No answer."
        if resumed:
            text += f" Resumed {thread_id}."
        if forked:
            text += " Continued from earlier-thread."
        if images:
            text += " Images: " + ", ".join(f"{os.path.basename(p)} {os.path.getsize(p)} bytes" for p in images) + "."
        if "cannot read PDFs" in prompt:
            text += " A PDF was named."
        if "request folder" in prompt:
            if not session_grant:
                path = sandbox["writableRoots"][-1]
                requested = {"fileSystem": {"read": None, "write": [path]}, "network": None}
                response = ask("item/permissions/requestApproval", itemId="folder", cwd=params["cwd"],
                               permissions=requested, reason="Need a writable folder")
                assert response["permissions"] in ({}, {"fileSystem": requested["fileSystem"]}), response
                session_grant = bool(response["permissions"]) and response["scope"] == "session"
                text += " Session granted." if session_grant else " Turn only." if response["permissions"] else " Denied."
            else:
                text += " Session grant retained."
        if "wait for steer" in prompt or "wait for stop" in prompt:
            followup = read()
            assert followup["params"]["threadId"] == thread_id
            if "wait for stop" in prompt:
                assert followup["method"] == "turn/interrupt"
                assert followup["params"]["turnId"] == turn_id
                reply(followup, {})
                event("turn/completed", turn={"id": turn_id, "status": "interrupted"})
                continue
            assert followup["method"] == "turn/steer"
            assert followup["params"]["expectedTurnId"] == turn_id
            if "reject steer" in prompt:
                send({"id": followup["id"], "error": {"code": -32600, "message": "No active turn"}})
            else:
                reply(followup, {"turnId": turn_id})
                text += " Steered: " + followup["params"]["input"][0]["text"]
        event("item/agentMessage/delta", itemId="answer", delta="All")
        event("item/completed", item={"id": "answer", "type": "agentMessage", "text": text})
        event("thread/tokenUsage/updated", tokenUsage={
            "last": {"inputTokens": 90, "cachedInputTokens": 70, "outputTokens": 6, "reasoningOutputTokens": 2},
            "total": {"inputTokens": 590, "cachedInputTokens": 470, "outputTokens": 106, "reasoningOutputTokens": 32}})
        event("thread/tokenUsage/updated", tokenUsage={
            "last": {"inputTokens": 30, "cachedInputTokens": 10, "outputTokens": 14, "reasoningOutputTokens": 3},
            "total": {"inputTokens": 620, "cachedInputTokens": 480, "outputTokens": 120, "reasoningOutputTokens": 35}})
        event("turn/completed", turn={"id": turn_id, "status": "completed"})
    else:
        raise AssertionError(request)
