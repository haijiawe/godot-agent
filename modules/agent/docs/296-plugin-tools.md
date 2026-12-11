# Hot-loaded Agent tool plugins

Dropping a folder into `.agent/plugins/` adds tools to the Agent without
rebuilding the editor. The Agent scans two roots on every `plugin.list` and
`plugin.call`:

- `res://.agent/plugins` — per project, versioned with the game.
- `user://agent/plugins` — per user, shared across projects.

## Minimal plugin

```text
.agent/plugins/hello/
  plugin.json
  main.py
```

`plugin.json`:

```json
{
  "id": "hello",
  "name": "Hello Plugin",
  "version": "1.0.0",
  "runtime": "python",
  "entry": "main.py",
  "tools": [
    {
      "name": "hello.echo",
      "summary": "Echo a string.",
      "capability": "workspace.read",
      "tier": "T1",
      "params": [
        { "name": "text", "type": "string", "required": true }
      ]
    }
  ]
}
```

The process receives two arguments:

```text
python main.py --request <request.json> --response <response.json>
```

Request:

```json
{
  "schema": 1,
  "plugin": "hello",
  "tool": "hello.echo",
  "arguments": { "text": "hi" },
  "project_path": "D:/game",
  "session_id": "s1",
  "call_id": "call-1"
}
```

Response:

```json
{ "ok": true, "data": { "echo": "hi" } }
```

On failure return `{"ok": false, "code": "process_failed", "message": "..."}`.
The plugin can also return `warnings`.

## Calling from the Agent

1. `plugin.list` — discover installed tools and their parameter schemas.
2. `plugin.call` with `{"name": "hello.echo", "arguments": {"text": "hi"}}`.
   This is a T2 write tool and asks for confirmation before spawning the
   process. In full-access mode the normal confirmation policy applies.

No editor restart is needed after editing `plugin.json` or the plugin script:
the next `plugin.list` / `plugin.call` scans the folder again. If a process
does not write a response within 30 seconds it is killed and the call returns
`timeout`.

## Safety

Plugins run as local processes with the same user permissions as the editor.
Only install plugins you trust. The manifest declares `capability` and `tier`
for discovery, but the process itself is not sandboxed; the confirmation gate
is the security boundary. Keep plugin tools focused and return structured
JSON instead of shell text.
