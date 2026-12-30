# library

The C code that installs and runs plugins for AI tools, with the program `spisor-host`.

It installs a tool's plugins, starts the tool with them, and gives each plugin its settings, secrets, log and network
access. It also holds the C conventions the other C repositories build on.

## Part of

- **weivel** is the plugin engine underneath: it loads plugins of several languages and lets them use each other.
  [weivel/core](https://github.com/weivel/core) is its core.
- **spisor** is the platform this repository implements.
- **forebay**, an AI proxy, is what runs on it first;
  [its repositories](https://github.com/forebay) are a good place to see it used.

## State

Not released, and nobody has it installed yet. There is no published catalog to install from.

## Build and test

You need CMake, a C compiler and [naula](https://github.com/naula/naula), which checks out the other repositories at the
commits `repo.json` names.

```
naula siblings
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build --output-on-failure -C Debug
```

### Compiling for Linux and macOS on another system

Before a push, compile what you changed for the systems you are not on. [Zig](https://ziglang.org/download/) is a C
compiler that brings the headers of both. In a POSIX shell, at the root of the repository, with the files as arguments:

```
for target in x86_64-linux-gnu.2.35 aarch64-macos; do for file in "$@"; do
    zig cc -target $target -std=c11 -Wall -Wextra -Wpedantic -Werror -DSPISOR_TESTING \
        $(printf -- '-I%s ' . include src runtime/src runtime/test runtime/testing runtime/testing/include host/src \
            host/test program test testing siblings/*/include siblings/*/docs/source/include siblings/download/src \
            siblings/naula/vendor/cjson) \
        -c $file -o build/check.o || echo "$target: $file"
done; done
```

- It only compiles. What a program is linked with, and what it does, is seen on that system alone.
- A call that needs `_POSIX_C_SOURCE` is refused when a header came before the macro: include the fixture that sets it
  first.
- `SPISOR_TESTING` declares what only a test may call, so leave it out for a file that is shipped. The paths CMake gives
  a test (`<NAME>_PATH`) and headers the build writes are missing here; those messages mean nothing.
- Leave out the files that end in `_windows.c`, and `secret_macos.c`: the headers of the frameworks are not in Zig.

## Reference

The rest is for people who work on this repository or build on it.

## What this is

The C conventions every spisor and forebay library shares, as one static CMake target,
`spisor_library`. A library written in C links it and gets, without writing any of it again:

- **Status and refusal** (`spisor/status.h`): `spisor_status` (OK, NONE, MALFORMED, REFUSED, OUT_OF_MEMORY,
  and OUTCOME_UNKNOWN where nobody can tell whether another program did what it was asked)
  and the size-prefixed `spisor_refusal`, which every definition of a library built on this one answers, so no
  public header of a library includes a weivel header. They restate weivel's `weivel_status` and
  `weivel_standard_service_refusal`, and `restatement_test` holds every size, offset and number to weivel's.
- **The value tree** (`spisor/value.h`): `spisor_value`, weivel's `weivel_standard_value` restated and held to it by
  the same test, one typed tree (null, boolean, finite number, text,
  list, record) for data a library only stores or hands back and whose shape belongs to someone else, such as a
  setting's value; `spisor_value_check`, `spisor_value_build` and `spisor_value_release`. `spisor/json_value.h`
  converts between a tree and the JSON a file on disk holds.
- **Definition helpers** (`spisor/definition.h`): what every library's definitions share, so none keeps its own
  copy: `SPISOR_SHAPE_THROUGH` and `spisor_has_shape` for reading a size-prefixed struct only through its first
  shape, `SPISOR_IS_EMPTY_ANSWER`, `SPISOR_IS_EMPTY_COUNTED_ANSWER` and `SPISOR_CLEAR_ANSWER` for the empty answer
  an operation fills, `spisor_refuse_as`, `spisor_refuse_shape` and `spisor_release_refusal` for refusing, and
  `spisor_overwrite` for a secret's bytes before they are freed.
- **One allocator** (`spisor/allocation.h`, `spisor/json_allocation.h`): every allocation in shipped code goes
  through `spisor_memory_allocate` and its family, cJSON's included, so an out-of-memory test sees all of them.
  `spisor_library` carries no allocator itself: each final binary links exactly one of `spisor_allocator` and the
  test-only `spisor_allocator_counting`, and the configure refuses anything else.
- **Setting shapes** (`spisor/setting_shape.h`): the closed vocabulary a setting's `shape` is written in, `"text"`,
  `"non-empty-text"`, `"number"`, `"toggle"`, `"on"` (a toggle that is true), `{"any": [S]}` (one of several),
  `{"list": S}`, `{"record": S}` and
  `{"fields": {name: S}, "required": [name]}`, growing only by appending; `spisor_shape_is_readable` refuses anything
  else, and `spisor_shape_holds` checks a value, naming the place inside it that does not hold. It is no JSON Schema:
  no patterns, ranges or references.
- **JSON reading** is naula's (`naula/json.h`): `naula_json_parse_keeping_last_value` reads one whole JSON
  document exactly as `JSON.parse` reads it, for the files a library keeps on disk; the library keeps no reader of its
  own. Nothing crosses a library's boundary as JSON.
- **Paths** (`spisor/path.h`): Node's `path.join` and `path.isAbsolute` for both platform rules,
  chosen by an argument rather than by the OS the code runs on, and basekit's `expandHome`.
- **JavaScript semantics** (`spisor/javascript.h`): Node's lossy UTF-8 decoding, as
  `readFileSync(file, "utf8")` reads a file; JavaScript's whitespace and `String.prototype.trim`;
  and `String(value)` for a parsed JSON value, which is also what a value used as a property key
  becomes. A library porting JavaScript takes these rather than writing its own.
- **Files** (`spisor/file.h`): Node's `existsSync`, reading a whole file, creating a directory with
  its parents, appending, and replacing a file so a reader sees the old content or the new, never a
  mix. A replace follows a symlink and changes the target, leaving the link in place (a dotfiles
  manager's), and refuses a dangling one; `spisor_replace_private_file` refuses any symlink instead
  of following it, and keeps the temporary file and the result owner-only (0600) from creation.
  `spisor_is_link` tells a link apart. UTF-8 paths on every OS.
- **JSON out** (`spisor/json_write.h`): `spisor_json_stringify_pretty` and `spisor_json_stringify`, exactly what
  `JSON.stringify(value, null, 2)` and `JSON.stringify(value)` return, down to JavaScript's key order.
- **JSON files** (`spisor/json_file.h`): `spisor_read_json_file`, basekit's `readJson` without the
  fallback (decode like Node, strip whole-line `//` comments, then `JSON.parse`), answering absent,
  unreadable or parsed; and `spisor_strip_comment_lines` on its own.

**What it is not.** It is not a library a plugin consumes: it has no declaration and no release of
its own, and it is reached only by another library's build. It holds no product logic either; what
an app registry means lives in `forebay/forebay-library`. `runtime`, below, is built on it and is a separate
target.

## The runtime library

`runtime/` builds `runtime`, a shared library holding the behaviour behind a plugin's `ctx.paths`,
`ctx.config`, `ctx.log` and `ctx.secrets`, so every language binding answers them the same way, and the registry of installed hosts with its change record, commands and install planning, which every host shares. It is a **host-only**
library: the host opens it for its own use, and it is **never passed in a plugin's `libraries`**. It is
not a plugin service, and it holds no events and no homes. Until publishing resumes it is opened
from a local build (`cmake -S . -B build && cmake --build build --config Release` leaves it under
`build/bin`).

Every operation takes the home, the places and the plugin's facts in its argument and keeps no state
between calls, so a settings file edited by hand is read afresh by the next call. The exceptions are
`secrets`, which reads and writes the OS credential store (Credential Manager, Keychain, Secret
Service), and that store may prompt the user, `weivel.host`, which holds one run from its start to its stop, and
`weivel.scope`, which opens scopes in the host that run began and keeps that host's log writer. Every operation is
safe from two threads at once: `secrets` serialises its rewrites of the secrets file under a lock file beside it,
which keeps processes apart as well, and a replaced file's temporary name is unique to its process and call and
created only where nothing stands.

### The definitions

Each service is a **definition**: a static C struct that begins with its `size`, then the provider's `context`,
then one function pointer per operation and one release per kind of answer. A consumer gets it from the
service's exported symbol, `runtime_<service>_definition_of`, a `const void *f(void)` whose struct lives until
the library is unloaded, and calls its operations directly. An operation takes the `context` first and a
size-prefixed argument struct, fills the caller's empty answer and, when it refuses, the caller's
`spisor_refusal`, and answers a `spisor_status`; the caller hands each back to the release for its kind. A
size-prefixed struct is read only up to its `size` and only ever grows at its end, so every struct's header
comment says where its first shape ends. Text handed in is NUL-terminated UTF-8 borrowed for the call; what an
answer points at is the provider's until its release. An empty answer has NULL storage and every count zero,
an operation refuses an answer whose array count arrives without storage, and an out-of-memory answer is left
empty.

`runtime_short_shape_test` calls every operation of every definition `runtime/library.json` declares that takes a
size-prefixed struct other than its refusal, through the built `runtime`, with each such argument and answer one byte
short of its first shape, and `runtime_empty_answer_test` calls every operation whose answer counts an array with that
count nonzero beside NULL storage; an operation taking no such struct is read and never called. Each call requires
MALFORMED with every answer untouched, every other input passed empty (an unsized pointer NULL with its count 0, an
enum its first value that is not 0, any other scalar 0), and an operation taking no refusal has every other input
passed a valid value and is held to its status alone, so every operation checks its argument and answer shapes before
a required input. A definition the first makes no call of fails, unless its caller names it as having no shape to
shorten. Both walk the description each
definition answers, its operations' parameters, its types' first shapes and the members its arrays name as their
counts, so an operation added to a header is checked without a test changing. The walk is
`testing/described_checks.c`, test-only, and `spisor_add_described_checks(LIBRARY <target> DECLARATION
<library.json>)` adds the same two tests, named after the library, for another one; each also holds
the library's text to its declaration first.
`declaration_test` holds every
header to one getter per definition struct it defines.

`runtime/library.json` declares the library in the weivel standard's format, `runtime` 0.9.1, each service a definition,
and names `runtime_contracts`, the exported function answering the text of its contracts. The build writes that text with
the standard's `weivel-describe`, from `spisor/status.h` and every `include/runtime` header but `pages.h`, for `pages.0`
from that one with `include/terminal`, or for a standard service from the standard's headers, so a language that cannot read
a C header binds a definition from it. It names the function answering each definition, `runtime_<service>_definition_of`
without the version an id may end in, or `runtime_standard_<name>_definition_of` for a standard
service `weivel.<name>`, and holds the three contracts each scope makes for itself, `spisor.http.2`, `spisor.routes` and
`spisor.session`. The build holds the finished library to its declaration and its text and stops at a difference.
`runtime/recorded.contracts` is the committed record of the text: `runtime_contracts` fails when a contract changes
without it, and says whether the change breaks who was built with the record. `runtime_offsets` compares every offset the
compiler chose with the text's, `declaration_test` the record with the headers, and `weivel_host_load_test` loads the
built `runtime` through `weivel/c`'s host and calls `paths` and `weivel.scope` through the registered definitions.
`runtime` links `weivel_standard` statically, and no other weivel library. It declares no `release`, since
every definition releases its own answers, and the binary exports its definitions and its text and
nothing else, which `runtime_exports_only_definitions_test` holds: what it links statically is hidden by
`--exclude-libs` on Linux and by an exported symbols list on macOS, generated from the same headers the test reads.
Each header documents its operations, what they take and answer, and every refusal; this file says what they
do together. A translation of a header in another language is checked against the `layouts` test program,
which prints every public struct's fields with offset, size and `sizeof`, and which the configure holds to the
headers (`cmake/layouts_check.cmake`). Operation names are the service's own in snake case; dotted names below,
such as `places.resolve`, mean that service's operation. No header a consumer reads names cJSON, though
`spisor_library` links it publicly: every build compiles `public_headers_without_cjson`, which includes each
`include/runtime` header, `spisor/status.h`, `spisor/value.h` and `spisor/definition.h` with cJSON poisoned and
off the include path.
`spisor_refuse_name_in_headers` (`cmake/header_isolation.cmake`) builds the same check for another library.

`include/terminal` keeps the contract `terminal.pages.0`, which the terminal library answers and whoever makes pages for a
terminal is given: its header, and its text in `pages.contracts` for a description that nests it. The library that answers it
checks itself against this copy, and `terminal_pages_text_is_what_its_header_says` holds the two files to each other.

| service | header | operations |
|---|---|---|
| `paths` | `include/runtime/paths.h` | `resolve` |
| `identity` | `include/runtime/identity.h` | `parse`, `folder`, `resolve` |
| `marketplace` | `include/runtime/marketplace.h` | `build`, `sources`, `read`, `lookup`, `remember` |
| `places` | `include/runtime/places.h` | `resolve` |
| `config` | `include/runtime/config.h` | `all`, `get`, `set`, `note` |
| `settings` | `include/runtime/settings.h` | `all`, `set` |
| `log` | `include/runtime/log.h` | `write` |
| `secrets` | `include/runtime/secrets.h` | `get`, `set`, `remove`, `clear`, `reconcile` |
| `registry` | `include/runtime/registry.h` | `register_host`, `get`, `list`, `forget` |
| `changes` | `include/runtime/changes.h` | `apply`, `reverse`, `settle`, `look` |
| `commands` | `include/runtime/commands.h` | `request`, `rename`, `remove`, `add` |
| `install` | `include/runtime/install.h` | `warnings`, `packages`, `plan`, `detect`, `entry`, `runtime`, `application`, `register_loader`, `by_id`, `ecosystem`, `plugins` |
| `fetch` | `include/runtime/fetch.h` | `get` |
| `catalog` | `include/runtime/catalog.h` | `read`, `sources`, `merge`, `check`, `current`, `resolve` |
| `cache` | `include/runtime/cache.h` | `install`, `installed`, `check`, `damaged`, `locate`, `platform`, `sweep`, `deploy` |
| `updates` | `include/runtime/updates.h` | `apply`, `check`, `rollback`, `recorded`, `run` |
| `boot` | `include/runtime/boot.h` | `read`, `write`, `resolve` |
| `processes.2` | `include/runtime/processes.h` | `hold`, `release`, `prune`, `ready`, `await_ready`, `record_run`, `live_runs`, `remove_runs`, `run_action` |
| `hosts.2` | `include/runtime/hosts.h` | `register_host`, `list`, `remove`, `provenance`, `start`, `layer_start` |
| `loader` | `include/runtime/loader.h` | `check`, `home`, `installed` |
| `detect` | `include/runtime/detect.h` | `on_path` |
| `lists` | `include/runtime/lists.h` | `plugins`, `applications` |
| `ui` | `include/runtime/ui.h` | `navigation`, `settings_view`, `plan`, `render`, `plugin_list`, `action`, `session` |
| `pages.0` | `include/runtime/pages.h` | `open`, `close` |
| `layers.0` | `include/runtime/layers.h` | `open`, `hold_for`, `look`, `close`, `users_environment`, `add_note` |
| `weivel.host` | `include/runtime/standard.h` | `start`, `started`, `tick`, `finished`, `stop` |
| `weivel.scope` | `include/runtime/standard.h` | `open`, and the scope's `config`: `all`, `get`, `set`, `get_tree`, `settings_file`; `secrets`: `remove`, `get`, `set`; `paths`: `cache`, `config`, `plugin`; `log`: `write`; and the scope's further service `spisor.http` (`include/runtime/http.h`): `open`, `read`, `open_cancel`, `cancel`, `limited`, `travels_in_clear`, `clear_note`; and `spisor.session` (`include/runtime/session.h`): `providers_of` |

Every one of these services is `hostOnly`: a host that loads the library gets it, and no plugin does. A plugin that needs one is
refused with `needs "install", which is not offered`, and reaches runtime through its own scope alone.

A file runtime keeps states its `format`; one that states none is of format 1 (`runtime/src/kept_format.h`). A file of any other
format was written by a newer version beside this one, and is neither read, written over nor deleted: secrets, the registry, the
record of what is in use, and a host's versions. Whoever needs what it holds is refused, naming the file, and nothing is swept
from the cache while such a record stands.

A record of a running process, who holds a run, that it is ready, what it runs and what an install keeps, begins with a head that
is frozen for good: `format`, `pid`, `started` (`runtime/src/record_head.h`). So every version can tell whether the writer of a
newer record still runs, and one function judges it for a launch, a repair, the end of a layer, a wait, a sweep and an install:

- while it runs, an older launch beside it refuses, names what helps, starts neither the application nor a layer, and ends
  nothing; an older window that is already open leaves the session to the newer one;
- once it is gone, or where the record names no process, it is stale like one of this version, and is written over or deleted
  where a stale one is; so are a session's wire record and list, which name none, while no layer of that loader is a newer one's. That is the
  one exception to never deleting a newer version's file.

A launch never starts an application whose front door is missing: told of no address, it would send every prompt to its own
service, whatever the user chose.

26 services, 126 operations. An id that ends in `.0`, as `layers.0`, may still change without a new id.

A `places` argument is what `places.resolve` answers.

### The standard services

`include/runtime/standard.h` serves the weivel standard's own definitions under the standard's ids, with the
standard's structs (`weivel/host.h`, `weivel/scope.h`). runtime's text describes each from the standard's own headers and
copies the config, secrets, paths and log a scope holds from the standard's text. runtime serves `weivel.host` and `weivel.scope` and declares none of `weivel.config`,
`weivel.secrets`, `weivel.paths` and `weivel.log`, which a plugin reaches only through its own scope.

`weivel.host` is what weivel's host program runs a loader's plugins on, one run a process, from a `start` answering OK
to its `stop`. `start` takes the program's arguments, each form led by its layer's language, as a catalog names a
plugin's: `<language> <loader id>` for a SERVE run, `<language> <loader id> in-process` for a SERVE run that serves the
process it runs in alone, `<language> <loader id> anchor` for the run that stands for such a front door in the loader's
session, or `<language> <loader id> action <plugin> <action> <input JSON>` for an ACTION run, and this
process's environment. An in-process run, as a host started inside another application's process makes, never reads or writes the
loader's holders and ready records, so any number of them serve at once, each in its own process; it publishes no ready
record, its ticks run no prune, and only a stop request ends it. The layer is the language-host item
`<language>-host` at the version its boot hint names, beside every library the hint names, and `hosts.start` plans the
run, a SERVE run as the loader's session start: only the enabled plugins the catalog lists in that language, and for an
ACTION only the action's plugin and the providers of what it consumes; a language the catalog lists no language-host
item for is refused, naming it. The layer holding the front door, that of the plugin the loader's registration names as
`frontDoor`, else of the first it `requires`, else the one language its plugins are written in, runs as the loader; any
other runs as `<loader id>.<language>`, and publishes its ready record and is held under that identity. Such a plugin the
catalog lists in no language, or a loader naming none whose plugins span two languages, is refused, naming them, as
no language could hold the front door. A layer reads all it has to know of its loader from the registration, so a loader
that is a program of its own has no further file for it. The front door's session start applies updates, and every other
layer's reuses the run it recorded, so one session applies once. Any other start, an in-process session's or an
ACTION's, reuses that run too while one of the loader's layers runs. The loader's own program, which shows its pages, is
no layer, and neither is another ACTION: beside those alone, as beside nothing, such a start runs what is installed and
in use, and a session's is applied as the front door's is. An ACTION never records anything but its own run record, which
keeps the files it runs and names the plugin as its `action`, so what the last session ran stays recorded to go back to.
Beside a session it adds the plugins enabled and installed since only when its own is one of them: a provider just
installed can log in while windows are open, and what the session runs stays at its version. The front door's session
start records, beside its own layer, the item of every other layer the loader's plugins run in at the version its boot
hint names, so `updates.check` repairs a damaged copy of any of them. A plugin enabled while a session runs therefore reaches a layer other than the front door's only at
the next session: that layer's start, even a later one in the same session, reuses the run the front door recorded. The plan loads every hinted
library with a binary but runtime itself, which the program was started with, and activates every plugin of that plan
`cache.locate` finds installed. An ACTION plan names its plugin by that plugin's manifest path, the very text the plan's
plugin carries, since the program matches it exactly; it names the service and method the action's declared `call`
names, which the program calls on the service the plugin registered, and its arguments are what `ui.action` merges from
that manifest. A located plugin whose manifest names no entry installed beside it, a plugin the plan does not run, an
undeclared action, arguments naming no run, a layer with no hinted version, an ACTION run from a program too old for its
plan to hold the service and method, and a second start before a stop are refused at start, which then leaves no run
record and no scopes begun; a refused SERVE start that is not in-process publishes its refusal to the ready record of
its identity. The start begins the scopes last, over the loader's home and the places.

Layers of one session call each other through weivel's wire (`weivel/wire.h`), planned by `hosts.start` for a SERVE
session start. A capability a plugin consumes is imported from every other layer whose plugins provide it, the first
such plugin's language each, whether or not a plugin of the consumer's own language provides it too, so a consumer of
many implementations sees all of them; that layer exports what its own plugins provide, never a mirror. A crossing is
planned only when a library both layers' boot hints name publishes the capability's contract in its `library.json`
`contracts`; a consumer whose only providers are in other layers and whose contract no such library publishes is
refused, naming the consumer, the provider and the contract. Only a library whose hint names a binary counts, since no
layer loads another. A crossing whose consumer has a provider of its own language is dropped where it would make layers
import from each other, so such a loader runs as if nothing crossed, and a layer that must import, directly or through
others, from a layer that must import from it is refused, since each would wait for the other to listen. An ACTION run
runs one layer alone, as an in-process run does while no session was formed for it, so a consumer whose only providers
are in another layer is refused there, as is a start that is no session start and one through `hosts.start`'s
definition, whose answer carries no crossings.

A session is its wire record, `<state>/wire/<loader id>.json`: one secret of 32 bytes from the operating system's
random source, and for each exporting layer the endpoint its run listens at, named at random anew for every run, so an
endpoint names one run. Each layer that crosses publishes in its ready record, as `session`, the endpoint it listens at,
those it connected to, which of them it cannot do without, and what it runs; it belongs to the session when the record
names them all
(`runtime/src/session_layers.h`). The front door's session start keeps the endpoint of every living exporter that
belongs and runs what this start plans, so it joins that one with the same secret, and names a new one for every other;
the secret is drawn anew once no exporter lives. On Windows an endpoint is a pipe `\\.\pipe\spisor-<random>`; elsewhere
it is a socket `<state>/wire/<random>.sock`, or, where that path is longer than the system's socket address holds,
`<random>.sock` in `$XDG_RUNTIME_DIR/spisor` when that variable names a folder of the user's alone, else in
`spisor-<user id>` in the system's temporary folder, refused when that one is a link, another user's or open to
others. Only the user may read the wire folder and record: mode 0700 and 0600 on POSIX, and on Windows an access list of
the user alone that inherits nothing, whatever drive the state lies on, one that keeps no access lists refused. What a
killed run left at an endpoint is removed when the record stops naming it. The plan's `crossings` carry the secret, the
layer's export, an import per layer it uses with the identity that layer publishes under, the identities importing from
it and its `session`; the plan the standard host answers fills its `exports` and `imports` from them. A program whose
plan's size holds neither is refused when a consumer on either side has no other provider, and otherwise runs without
them, which the launch says.

The record's `repairs` keep what became of the layers the session lost or never had (`runtime/src/session_repairs.h`):
each such layer is *away*, with the text the user is told and its cause (given up, could not start or left out), or *started again* beside the session at an endpoint of its
own, and how often it ended is remembered for 15 minutes. A front door's start imports from none of them. A layer whose
session's front door was started without it, as when its first plugin was installed while a window was open, refuses to
start with `waits` beside its refusal, since the front door connects to no layer later. What an ended run left at its
endpoint is removed as its end is noted, though the front door still names it. While any launch or application still
running holds the session, all of it lasts, even in a moment in which no layer runs. The first launch after that forms a
new session, which keeps only the ends, so a layer that was given up is started once more, and given up again at its next
end. A launch whose layer beside the front door ends before it is ready opens without it and says so, and the layer is
started again while the application runs as after any end, or stays away once given up or when the front door has another
provider for all it offers. So does one that refuses to serve, and so do several at once, each leaving the next attempt
of that launch without it, and so does one that is ready but answers the front door no connection: it is left running and
asked again after 2 seconds, and ended only when it does not answer the second time without having served in between, since a busy machine is slow too. One
the front door had no thread or memory to ask is never ended for that. Only what the front door itself refuses, a contract that does not match included, refuses the launch. Each run's end is counted once, by its start time, and what a layer publishes as its `session`'s
`build` (what it runs and when that was installed) starts the count anew once it differs.

A host program connects to each import once and tells its provider nothing of a connection, so the run looks after
the session itself (`runtime/src/host_run_session.h`). Before it publishes that it is ready, an importing run connects to
each exporter as the program did and reads what it offers (`runtime/src/crossing_check.h`): a capability no provider
there offers under this layer's contract is its refusal when its consumers have no other provider, and a warning launch
writes to stderr when they have. While it serves it looks every second at the exporters it connected to. Once one ended,
calls to it fail, and the run goes on: when each consumer has another provider, and otherwise for as long as the record
says that a launch repairs the layer or gave it up. When none says so it ends, so an application is refused its
connection rather than answered without its provider and without a word. A run nobody holds
stays while a layer importing from it runs, so in an ordinary close the importer leaves first and an application opened
again before the exporter left joins that one.

A plugin learns which others its session was to run from its scope's `spisor.session` (`include/runtime/session.h`), since the
host hands it only the ones that are there. `providers_of` names every plugin that provides a capability or a service,
with its state as the call finds it and the reason the window was told. Which there are belongs to the session and not
to a run of it, since a front door that is replaced reads settings the user may have changed beside an open window. A
plugin of the run's own layer stands as its activation went, never as a ready record says, which in an application is
its anchor's (`runtime/src/session_view.h`). One of another layer stands as `repairs` and the layer's own look say
(`runtime/src/session_standing.h`, `runtime/src/layer_look.h`, by which the launch judges too): a repair counts only
while somebody renews it, and a layer that is ready serves only once this run is connected to it. What cannot be read
is refused, never answered as none. A plugin serves on after the user switched it off, so whoever asks others for something
asks `switched_off` first, which reads the loader's settings alone. Settings that cannot be read, or name no plugin at all,
switch nothing on or off: what they last said holds, and the answer says why. `setting` answers one of the plugin's own
settings as it stands, for a plugin that takes a change while windows are open, and says so when a file is cut short or went
since, where `weivel.config` would read as if the user had set nothing. A reason is for the user's screen, since it can hold paths and a plugin's own
words.

A plugin whose manifest declares `frontDoor` is a loader's front door, and runs only in the sessions of the loaders whose
standard requires it, however the settings enable it (`runtime/src/front_door_choices.h`): the portable settings are every
loader's, and one loader's proxy would else listen in another's application. Such a plugin is neither missing there nor
said to be enabled since. One that two loaders require runs in both, and one that no loader requires in none. The manifest
alone decides, so it stays right once the loader that required it is removed.

The first launch of a session writes that list beside the wire record (`runtime/src/session_list.h`), what each enabled
plugin provides and which are not installed, and every later launch and every run takes it over until the last window
closed. A plugin disabled meanwhile stays in it, *switched off* while it runs and *left out* once nothing runs it. One enabled since is *enabled
since*, and joins the list when a front door of the session runs it. One that was enabled and not installed is refused
until it is installed, and *left out* from then on; disabled without ever having been installed it was never part of
the session. A list that is gone or cannot be read while somebody holds the session is refused. A front door inside its
application keeps the list under its own process, which is the window there; were that file removed, the next host in
the process would begin anew. A launch whose window is the first replaces what still runs of a session that was to run
other plugins. It says which enabled plugins are not installed and, for a session without a provider, that prompts go
to the application's own service although one was enabled since (`host/src/session_vendor.h`).

A loader may declare under `application.entry.earlier` which files a version of it from before spisor left in the
application's folder: `{paths, message, fix}`, each path under `{{home}}` or `{{entryRoot}}`. An install that writes the
entry names those it finds there in the loader's row, and neither moves nor reads them. Only the `install` command also
says it on standard error.

A file or folder under `{{entryRoot}}` that an installed version declared and the one installed over it does not is taken
back through the change record, once the new entry stands; what is held open, or what the user changed since, is named
in the loader's row instead and looked at again with the next install. A file the record does not name is never touched. That folder belongs to the entry
alone: what a plugin records there under the loader's id is taken back as well. Outside that folder nothing is, and neither is a member of a settings file, since the
loader's plugins record changes under the same id (`runtime/src/entry_leftovers.h`).

A front door that runs inside its application (`application.entry.runsInProcess` in the loader
standard) is a process no session may start, replace or end. An *anchor* stands for it: the first layer of the session,
under the loader's identity, which applies the updates, names the endpoints and is replaced as any front door is, but
runs no plugin and connects to no layer. The host program of a layer beside the front door runs it, a native one if
there is any, since that is installed and can run where the front door's own may need a runtime only the application
brings. The in-process run reads the session's wire record and only imports: from every layer that runs, each of which
serves any number of such runs at once. It publishes nothing, starts without a layer that ended or refused, noted in the
record or not, leaves the updates to the anchor, and never ends for what becomes of the session, since only the
application knows which answers still run in it: while a layer is away, calls to it fail. The keeper says when a layer
serves that did not, one repaired or late, and the application then stops the run once none of its answers runs and
starts the next, which reaches every layer. A process runs one at a time. No layer can import from the front door inside
the application, so a layer with a plugin that has no other provider refuses to start, naming both plugins, and the
session goes on without it: the anchor never waits for it, launch and the keeper say on stderr what to change, and as
only that can bring it back it is not started again as one that ended is.


`hosts.layer_start` is how anything starts those runs, so no caller decides a layer, an argument order or an identity:
for a loader and a mode it answers each layer's language, identity, executable, arguments and environment. A SERVE
start answers one layer per language of the plugins a start resolves, the front door's first, or its anchor, which a
loader with no other layer needs none of; an IN_PROCESS start the
front door's layer alone, refused when no plugin holds the front door or that language's host item carries no
`inProcessEntry` in its bundle's `host.json`; an ACTION one layer, its plugin's. A layer of language `L` starts the
entry of `L-host`'s bundle as that catalog item's runtime says: a native one runs the entry itself with
`<runtime binary> L <loader id>`, a javascript one runs Node with the entry and the same arguments. Two languages on one
runtime are two layers, each started from its own item. A layer reads each plugin's language from the catalog
spisor-host's settings name, since install records the catalog source there alone.

`spisor-host launch` (`runtime/src/launch_session.h`) forms or joins the session of a loader of two layers or more under
its launch lock, `<state>/processes/<loader id>.launch.lock`, one launch at a time: it first joins every layer that
runs, so none leaves for want of a holder, then keeps each that belongs to the session, and starts the others, the front
door first and each once the one before it published that its run is planned and recorded, so they reuse the run and the
crossings the front door recorded. A layer that belongs to the session no more is replaced: the new process waits up to
10 seconds for the old one to finish and give up its port and files, then ends it. One that belongs is never replaced,
so a layer that came too late for the front door that runs is left out, and launch names its plugins on stderr and that
they run once every window of the loader is closed. Layers run on for a few seconds after the last window, so a launch
that finds the session held by no other forms it anew when a layer came too late for it or is away. A layer that runs but has not said so lately, as after the machine
slept, is given 3 seconds to say it, and one that is leaving 10 to end its plugins, which then does not count against the
time the layers have to start. Launch then waits for every layer to be ready. One beside the front door that ends or refuses
before that is left out as above, and so is one whose program cannot be started, named with why and what to do. One that
is not ready 10 seconds after its own start is late (`runtime/src/session_hanging.h`): the window opens without it and says
so, it goes on starting, uncounted, and joins once it is ready, which the window says too. So several slow ones are
waited for at once, and one that waits for another is late with it, but is not held to have ended when that one did; when
it can do without that one it is started again without it after 20 seconds. A
provider that needs 12 seconds is there after about 15, as the front door in use leaves within 5 once it is replaced.
The window says so too when it only waits for a pause: a connection stays open for some seconds after an answer (6 between
one application and Node's server), so a turn that asks more often than that lets nothing in.
That a layer is there is only said once the front door that serves reached it. When the front door could not be started
again for it, the old one goes on, the window says when that is tried again, and after four failures that the layer
stays out until every window is closed. The same goes for one that a front door did not reach and goes on without.
A window opened while one still starts shares that one and starts no other, and time the machine slept counts for
none of this. Only one that is still not ready after 60 seconds is taken to be stuck: it is ended, which counts as one end, and
started again. A window waits as long for a layer another window is starting again after its first end; it opens without
one that pauses between ends, is on trial or was given up. The front door has 10 seconds for each layer, and a launch
refused for it names the folder of the plugins' logs. A layer that is stuck cannot notice that nobody holds it, so a
launch that fails, is interrupted or closes ends what is still starting once no other window is in the session, with its
record and socket, and the next launch ends what a launcher killed hard left. Neither counts as an end. A layer nobody
holds has its holders name nobody and then ends its plugins; where the window closes meanwhile, it waits up to 10 seconds
for that and ends only what still runs then, so a plugin can save what it holds. An ordinary close waits for nobody:
a layer that begins to leave after it and has not left within 10 seconds ends its own process, with a line in the
loader's log that names the plugin. A
window opened right after the last one closed takes up to 5 seconds more, until the front door that still runs has left,
and as long as a plugin of that session takes to end, at most 10 seconds.

`spisor-host session <loader id> --for <process id>` (`host/src/command_session.c`) is launch without the application:
it forms or joins the session as launch does, holds it for a process it did not start, and looks after it as launch does
until that process or its own standard input ends, then closes it, also while it still opens. A layer that is leaving by
then is given its 10 seconds first, and ended when it hangs; one that begins to leave only once the last holder let go
is waited for by nobody, as with launch, and ends itself when it hangs. Only a signal cuts the wait short, as Ctrl+C
does for launch, and leaves such a layer to itself. It writes the line `ready` once the session is open, then `changed`
each time a layer serves that did not, looking every second. A provider that is slow or hangs costs it what it costs a
launch: it says ready without that one. Nobody has to read what it writes. An input that is already over when it starts
is refused. The entry of a loader whose front door runs inside its application starts one for each such process, keeping
the other end of its input, so a killed application ends it too; when it is killed as well, the layers end once they
find no holder alive, each known by its process id and when it started. Several may hold for one application: what one
lets go of as it closes, another holds again a second later.

A loader that is a program of its own opens, holds, looks at and closes its session through runtime's `layers.0`
(`include/runtime/layers.h`), and both commands open theirs through the same code (`runtime/src/layers_session.h`). What
a session says waits in a queue (`runtime/src/said_queue.h`) that a thread without any lock hands over, so a program
whose output nobody reads keeps no other launch of the loader from forming its session: only its own opening and closing
wait until it was taken. A program names its own version, and one that is not in use any more is refused with "start it
again" before anything is switched. Its opening is answered how the front door is reached and what that plugin declares
of its settings, in the version the session runs: a window that joins one goes on with the version it began with. A look
answers for each plugin the user enabled whether it serves, is awaited, stays away, is not installed or was installed
since, and for each layer that serves a `run`, raised once it started anew or moved. It waits for no repair and starts
nothing. A session takes one call at a time and none from inside the program's own callbacks, and it is held for one running
process beside the program: another process that is given the id of one that ended holds nothing.

While the application runs, a thread of launch looks at the session every second (`runtime/src/session_repair.h`), one of
a front door alone too, and closing the application ends whatever it is at. A layer that ended is started again
beside the front door, which is replaced only once the new one is ready, as it connects to a layer once; from the
second end on the layer waits 2, then 8 seconds to be started, and has to last 5, then 20 before the front door is
replaced for it. A front door that serves is replaced only while nobody is connected to it
(`runtime/src/open_requests.h`), as that would cut the answer: the layer that is ready waits for each connection, for 10 minutes at
most from when it was first seen, which is what an application gives one answer, and as long when the system does not say
who is connected. After 20 minutes in all the front door is replaced whoever is connected, which can cut an answer, as
clients that never pause would keep the layer out for ever. A window opened meanwhile says on stderr which plugins are paused, why, and when the layer is started
again. After the fourth end within 15 minutes it stays away, but ends before a run of 10 minutes or more count no more. One whose consumers all have other providers
is started again and joins as any other. Launch
says on stderr which plugins stay away and why, and when the front door itself is given up or came back with another
environment. A front door that refuses to start as the settings cannot be read has not ended: launch names the file once
and starts it again every 2 seconds until it can. When stderr is a terminal it says all of that once more after the application ended, which may have drawn
over it. A window whose front door was given up holds no layer any more, but is noted as open under
`<state>/wire/<loader id>.windows` (`runtime/src/session_windows.h`), so the next window joins its session: one is begun
anew only once every window is closed, which the launch and a front door that starts ask in one place
(`runtime/src/session_open.h`). When those notes cannot be read, the window says so and what to do. A repair reads the loader's layers again, so it starts them as they are installed by then. A process is
only ever ended when something proves who has its id now; `runtime/src/process_alive.h` lists every proof there is.
Launch
starts the application with the front door's environment, but for the placeholder when the
application has a login of its own as the standard's `application.proxy.ownLogin` describes it (a variable it names
holds text, the placeholder's variable holds another token, or its state file records an account or a key). An account
whose tokens the application emptied in its `tokenFile`, as one may when a renewal is refused, is no login, so
the next target answers; a file that is missing or unclear, and a system named in its `notOn`, leave it one. Launch
decides this in its own environment, since one run serves every launch holding it. When the proxy declares `modelVariables`
(`tierModel` and `tierModelName`, in which `{{TIER}}` stands for a tier in upper case, and `model`), launch also reads
the stored model map in the setting the front door declares as `frontDoor.modelMap`, `setting:<key>`, for the same
reason. A stored model map has one shape,
`include/spisor/model_map.h`'s, which forebay-library's routing reads too and which `SPISOR_MODEL_MAP_SHAPE` states as
the `shape` the setting holding it declares, `model_map_shape_test` holding both to one verdict on every vector of
`test/vectors/model-map.json`: an object of tiers and `default` to chains,
each a list of `{provider, model, name?}`, or `{ownLogin: true}` for the application's own service on the login the
application sends, served first entry first. A slot that holds the own login at any place is handed no model, nor is what
answers it asked for: that login answers only the names the application itself asks for. An application without a login is
told so at the start. Each other tier is handed its own name, `prime` as `prime`, and to show the first entry's stored
`name`, else the model id, since the catalog's name needs the plugin; `default` is handed `default` under `model`. The
front door answers such a name with what the map holds at that request, so an open window follows a map changed since,
which it could not by a model's id; what it shows, and its limits, stay those of its start. A fault in the map (no object, a tier that is not letters, digits and _, a chain of another shape, a value
with a control character or a space at either end, a tier whose variable an earlier one set) is skipped with a warning
on stderr and never stops the application starting, and so are settings that cannot be read; only a front door declaring no `frontDoor.modelMap` is refused.

Launch adds what else the standard's proxy declares for a session (`host/src/launch_environment.h`), each only when the
user's environment holds no variable of that name, an empty one included, so the user's own always stands:

- **Nothing while nothing is mapped**, for an application whose own login a map can name (`ownLogin.label`): that login
  answers until the user maps a model, and its service knows the application's own names for its models alone. So the front
  door is asked nothing, no tier is named, no limit set and no provider warned of. What follows holds once a model is
  mapped, and for an application whose login has no label.
- **The tiers left out of the map.** An application keeps the sizes of its own models for a name it knows, whatever
  answers it. So when a provider serves the session, launch asks the front door for each of `modelVariables.tiers` the map
  gave no model, a GET of `listing`, `/` and the tier answering the `{id, ...}` its own routing would serve. The tier is
  handed its own name, and to show that model; while a provider is awaited it is handed the model itself. Where the user mapped anything, only the mapped models set the session's limits below, and what answers a tier
  left out is handed only when its window and output limit are known to reach them; else the tier gets the name
  of the default slot, or of the first mapped of `tiers`, and what that slot shows. Where nothing is mapped, the models handed set the limits,
  and one that holds back what else answers is named, with the setting to map a tier in. A tier nothing answers, or
  a model whose id begins with `ownModels`, is left to the application. A tier is handed at the start alone, so what a
  provider lists later than its layer is ready counts from the next start.
- **A provider that may still join** (`host/src/session_awaited.h`), as its layer is late or started again. With nothing
  mapped each tier is handed under its own name, `little` as `little`: the front door decides who answers that at every
  request, and the application, knowing no such model, keeps to the session's window, while a name of its own would have it
  count on its own model's. What such a provider offered at earlier starts counts for the window, else `assumed`, which is
  learned as the application ends. While no provider is there at all the front door is not asked, since it passes a
  question on as it does without providers. With something mapped a tier left out stays with what answers it at the start,
  as what joins later may be smaller than what the user mapped. Either is said.
- **`modelVariables.beside`**, as it stands, once a model is mapped or handed.
- **The window.** A GET of `listing` answers `{data: [{id, ...}]}`, and `window.variable` is set to the smallest number
  it holds under `window.member` for the models that can answer, fallbacks included. A model listed with none, or 0,
  counts with the declared `assumed` one, and the line naming it says, in the words of `stateAs`, where to state the
  real one. A model not listed at all belongs to a provider that is slow or to none: it counts as it did at an earlier
  start, else with the assumed one, and its line says that instead. The sizes met are kept in
  `<cache>/hosts/<loader id>/sizes.json`, asked for once more when the application ends if one was missing, so the
  first starts beside a slow provider assume a size until one session outlives its answer. A kept size no model can have,
  from a damaged file, is ignored.
- **The reply limit**, unless a slot holds the application's own login, whose replies it would shorten too: the front door
  then lowers the reply for whoever has a small model. A window under `window.output.below`, the user's own included (`64k` and `1m` are numbers), also
  gets `window.output.variable`: `share` of the window, never over what the listing holds for that model under
  `output.member` nor `most`, since an application keeps room for a whole reply free. A model whose window is under
  `usableFrom` is named as too small for the application.
- **Where a conversation on the application's own login is shortened** (`window.compaction`), once models stand beside that
  login in the map. The application asks the login for a model it knows and goes by that model's context whatever
  `window.variable` says, so a conversation would outgrow whoever is to take over. It is told to shorten it while the smallest
  of those models still has room for it and a reply, and the user is told from how many tokens on. `variable` takes the
  window it shortens `kept` tokens before, at least `least`; `percentVariable`, for a smaller model, the part of `least` without
  its last `percentKept` that may be filled. From `unneededFrom` on it does so by itself and is handed nothing, and either variable
  the user set stands (`src/session_compaction.c`).
- **`sessionVariables.variables`**, when a provider serves the session, each switched by the loader's setting
  `variables.<name>`, true or false, and by `sessionVariables.default` for a user who set none. Those that
  `sessionVariables.onlyWithPlaceholder` names hold by that default only for an application handed the front door's
  placeholder, so one with a login of its own keeps what they would cost it.

A provider serves the session when an enabled plugin's manifest provides `providerCapability`. A session with no provider
and nothing mapped gets none of these. A member the standard's `modelVariables` or `sessionVariables` misspells is
refused, as is one naming `PATH` or a variable the proxy declares elsewhere.

The application's environment carries `SPISOR_LAUNCH`, the launch's note (`runtime/src/launch_note.h`): the variables it
changed, each with what the user had there, and the first 4096 bytes of what it told the user, with how many lines more. A
launch inside the application gives each variable that still holds the value noted back as the user had it, or drops it
where they had none; one changed since counts as the user's. The note is readable for everything the application starts, so
of a variable that may hold a secret it has the name alone: the front door's address and the one it replaced, the
token beside it and those of the application's own login, or what a program names as `secrets` of `layers.0`'s `add_note`.
Such a one stays inside the application as the launch left it, which a launch in there tells the user of, and is noted by its name alone by that launch too, whatever it knows of it.
Where the note cannot be read, nobody inside knows which variables hold a secret: all stay as they are, which the first
launch in there tells the user of, and that launch and every one further in notes names alone.
`spisor-host hook <loader id> told-at-launch <member>` prints what was told as
`{"<member>": text}`, and nothing when there was nothing, so an application whose start hook shows such a member to its
user shows the lines its own screen drew over.

On Windows an application npm installed is a batch file, `<name>.cmd`, and the command shell that runs one cuts a
command at a line break and takes 8,191 characters. Launch therefore starts the program such a shim names itself
(`cli/npm_shim.h`), with the interpreter beside the shim or on the PATH, when the file is word for word what npm
writes, the program is an `.exe` or `.com` and the interpreter is not `cmd`. Any other batch file still runs in the
command shell, and an argument holding a line break or one of `" % ! & | < > ^` is refused with its reason: a batch file
that starts another one, calls it or sets a variable to its arguments has them read once more than they can be escaped
for, which would run what follows an `&` or replace a name by a variable's value. A longer line is refused too, as is
one past the 32,766 characters Windows hands any program. `spisor-host action` runs the one layer
an action answers. NO_COLOR counts, in every start, only when it is set and not empty (no-color.org), and `ui.session`
answers that decision as `no_color`, so the interface draws without colour exactly when C does.

`processes.run_action` is how an interface runs a declared action, so the program starts no process itself: it asks
`hosts.layer_start` for the ACTION start with a result path under `<state>/results/` named by its pid, a counter and 64
bits from the OS's random source, so two processes sharing a pid and a state place never share a name, and never one
something already stands at; it starts the child with its standard output on the null device, and its standard input too unless the action takes a
secret, the environment given and, on Windows, `CREATE_NO_WINDOW`, waits for it, then reads the result file and deletes it,
whatever happened once the child ran. A failed run's `failure` is the reason its plugin's action failed with, and without one the last 4096 bytes of its
standard error, where its
error is, starting at a character, each invalid byte and NUL as U+FFFD; its `exitCode` is never negative, a Windows code
being the unsigned one Windows reports. An environment given as NULL with a count of 0 is this process's own, in
`run_action` as in `ui.session`. A running action is stopped through a cancel: `open_cancel` makes one, the caller passes
it as the argument's `cancel`, and `request_cancel`, from any thread, stops the child and every process it started that
stayed in its job object (Windows) or process group (elsewhere); `run_action` answers once they have ended,
`cancelled` 1 with a failure saying so. What has not ended five seconds later may still run, which a sentence says as below. Before the child starts it ends the wait for the settings, which a run that changes
one waits for five seconds at most. A change that has to be taken back after the run has five seconds of its own; where that
fails, a sentence says what stays in which setting, why and what the user can do, since the plugin may reach it still. It stands
once, behind the text every caller shows anyway: `failure` for a run that failed or was stopped, `said` of the result for one that
succeeded, `say` for one that asks, and the detail of a refusal; `spisor-host action` writes it behind what the action said and
exits as the action did. A run beside what a killed one
left is refused while that cannot be taken out. A descendant that asks to leave, through `CREATE_BREAKAWAY_FROM_JOB` on Windows
or `setsid` elsewhere, is let go on every OS, as a host an action starts to outlive it must be. A request after the child
exited by itself stops nothing. On POSIX the child leads a process group of its own, so a terminal's SIGINT or SIGHUP
no longer reaches it: an interface that quits on a signal requests the cancel from its own signal handling. A cancel stays requested, so one requested before its run starts stops it at
once, and it is held by one run at a time. C decides no deadline: how long an action may run is the caller's to decide,
on quit or on its user's word. `spisor-host ui [<loader>]` starts the interface the install chose, the item
spisor-host's `interface` setting names, else the catalog's only interface item, never one named in C: its bundle's
entry, run with `ui <runtime binary> [<loader>]`. With a loader it runs in the terminal as
spisor-host's child, which starts that loader's application when the interface says so, and without one in spisor-host's
place. Without a terminal it refuses and says to run it in one. A headless install refuses, the fix naming the
`interface` setting and the catalog's interface items.

`started` takes every plugin's outcome, and a plugin that was refused or failed is left out while the run carries on
with the rest, as the archived host quarantined one; an ACTION run whose own plugin was not activated is told to
`finished` as a failure by the program, and the user reads the plugin's own reason in its place. A SERVE run then publishes to the ready record of its identity that it is
ready when every plugin activated, and otherwise a refusal naming the first that did not. Before that, once its start
is planned, a SERVE run that is not in-process publishes that it is planned, and any run whose plan imports waits in its
start for each layer it imports from to be ready, so the program finds that layer listening when it connects; that
layer's refusal or its end is the run's own refusal, naming both layers, and the wait ends once nobody holds the run,
as when its launch gave up. Each record is `{pid, started, publishedAt, publishedAwake}`, `started` telling the process from a later one
of its id and `publishedAwake` its age on a clock that stands still while the machine sleeps, with `frontDoor`, or `refused` and `fix`, or
`planned: true`, `waits` beside a refusal, and `session` and `warnings` for a layer that crosses; processes' `await_ready` waits past a
planned record, and a crossing run that ends takes its record away unless it is a refusal. The layer holding the front
door publishes `frontDoor`: `address`, `http://127.0.0.1:<port>`, `authorization`, the whole value of the
`Authorization` header it accepts, and `authorizationSetting`, the key of the setting that holds it, for a refusal to name. The front door declares that port as `port` access with
mode `listen`, a number or `setting:<key>`, and the setting holding the authorization it accepts as
`frontDoor.placeholderAuthorization`, `setting:<key>`; the run reads both after `started` from that plugin's settings,
so the plugin reports nothing and the authorization has one owner (S-126). One that names no such setting is published
without an `authorization`, one that declares no such port, as it runs inside its application, without a `frontDoor`,
and one whose port or setting cannot be used refuses. Under which names an application reads the two is the loader's to
know: `spisor-host launch` writes `application.proxy`'s `baseUrlVariable` and its placeholder's `variable`, the token
after the `authorizationPrefix`, and starts nothing where such a loader's front door gives no address or no such token. A
front door that says `frontDoor.entry`, `path`, lets in
only the windows of its session: it is told a secret (`include/runtime/session.h`, `entry`), its record says `asksEntry`, and
a launch hands the application `http://127.0.0.1:<port>/<secret>`. The secret is in `<state>/wire/<loader id>.entry`, which only
the user may read (`runtime/src/session_entry.h`), one for all windows of a session; a front door started again keeps it, and
the first window of the next session has another drawn. The last eight are kept beside it, so a front door can tell a window left
over from another program, and removing the loader deletes them all. No record, message or log holds it, a front door that cannot be told
it does not start, and a launch that finds none refuses. Any other layer publishes no `frontDoor` (S-114). `tick` is a
SERVE run's alone, since an ACTION run never ticks (rev 224), and acts only through its `now`: at hosts.start's timers
it stamps the run record and runs `processes.prune`, every 5 seconds, and `updates.check` with the versions
`cache.locate` could not run as damaged, every hour in the layer holding the front door alone, the first tick taking
both, and answers the earlier due time as its next tick. A prune that finds no holder alive or another live process
recorded as the loader's host and running, or six failed turns in a row, ends the run; a recorded host whose process is
dead counts as none, so a host that crashed or ended never ends the next one.
A SERVE run that ended, by itself or as a call of it failed, or whose program was asked to stop (SIGTERM or SIGINT, on
Windows Ctrl+C or Ctrl+Break), has 10 seconds until its `stop`, in which a sleep of the machine does not count: a thread
of the library's own then ends the process, whatever a plugin holds the program in, with a warning in the loader's own
log that names the plugin that has not left, and takes the run's records with it as `stop` would
(`runtime/src/host_run_leaving.h`). What of that takes over a second is left undone, as on a drive that is gone. The
library hears the signals itself from the moment such a run starts, beside the program, which tells it of the request
only with `stop`, after the plugins left; the 10 seconds of a request heard before the run exists begin once it does. An
in-process run never ends its application, and an ACTION run is given no such time, since its action may take long: it
holds no port and no ready record, and its run record goes with the next look at a process that is gone.
A process forked during a run uses nothing of `weivel.host` until it is another program (exec): it has a copy of the
run, which is its parent's, so its own `start` is refused as a second one.
Each failed turn, a refused check and each version a
check refused are written as a warning to the loader's own log. `finished` records how an ACTION run's action ended, and
`stop` ends the scopes, removes the run record and answers the exit code: 0 for a SERVE run that ends on a stop request
or its holders' word and for an action that answered, 1 for an action that threw or never ran and for a run a call of
which failed before it ended.

When another program listens on that port as a run of the front door starts and has not let it go within 2 seconds, as a
front door that just ended does, the run takes the next free one, writes it to the setting in the application's own
layer, since the portable one can be another machine's too, and has the launch tell the user
(`runtime/src/host_front_door.h`). A setting an access entry names as a `port` takes a whole number from 1 to 65535 and
nothing else.

`standard_host_test` holds each argument form and refusal of a start, `host_progress_test` the ready record, the
timers, an in-process run beside another host, a dead recorded host, the exit codes,
the time an ended run has to leave and every call out of its order,
`host_tick_threads_test` a plugin's `config.get` through its scope while another thread's tick waits on a stalled
catalog source, and `out_of_memory_host_test` fails every allocation of a start and its stop, and of the calls between
them.

A scope opens only once a host has begun the scopes, as `weivel.host`'s start does, and its `open` reads the
plugin's manifest: the `id`, the `config` record and the `settings`, each declaration a record whose `layer` is
`application` or `portable` when it has one, whose `type` is one of `text` (also when it has none), `secret`, `number`,
`toggle`, `choice`, `multi-choice`, `path`, `list`, `key-value` and `structured`, whose `choices` are a list of texts
when it has them, and whose `shape`, when it has one, is read as `spisor/setting_shape.h` reads one and narrows its
type: a `list` takes only `{"list": "text"}` or `{"list": "non-empty-text"}`, a `key-value` only the same as a
`record`, a `structured` any shape, and no other type one. A `choice` or `multi-choice` needs a non-empty `choices`.
It refuses at open a manifest one typo breaks, an unknown layer or type, choices that are not texts, a choice with no
choices, a shape it cannot read or on a type it cannot narrow, a default in `config.defaults` that its setting's
declaration would refuse on a set, a declaration or `config` that is no record, no `id`, or a config name or id no
settings file can be named by, so one typo refuses that plugin rather than every later read. The scope's `config` answers `config.all`, `get`, `set`,
`get_tree` and `settings_file` for that plugin alone. `all` and `get` are flattened: a record's members become dotted
keys, a text, number or boolean is offered as the standard's kind, and a null, a list, a member whose name is empty or
holds a dot, and a declared secret are not offered, so a get answers NONE for them. `get_tree` answers the setting at a
dotted key whole as the standard's value tree, a list or a record as well as a text, number, boolean or null, and NONE
for an absent key, a declared secret or a key inside one. `settings_file` answers the absolute path of the plugin's
application settings file, `<config folder>/<config name>.json`, the one its `set` writes a key no declaration places
elsewhere, which need not exist yet. A set of a declared secret is refused, since only `weivel.secrets` reaches one. Its
`secrets` are runtime's `secrets` under the plugin's id alone, in the host's secret places; a secret is UTF-8 text
without a NUL byte, as every place runtime keeps one holds, and other bytes are refused. Its `paths` answer folders that
are the plugin's alone, named by its id: `cache` its folder in the cache place, and `config` and `plugin` its own
folder, `<portable>/plugins/<id>`, which holds its portable `config.json`, or its folder in the application's plugin
folder for a host with no portable layer; each is resolved once at open. Its `log` hands each entry, its fields appended
as compact JSON, to one writer thread the started host owns, which appends it through runtime's `log`, so a write never
waits on a file; the writer holds at most 1024 entries, a write beyond them is refused, and the host's end writes every
entry handed over before it returns, after which a write is refused until the next begin. A TRACE entry is dropped,
since runtime's log keeps no such level. A scope keeps its own copy of the host and the manifest, so it outlives the
host's end, and releasing it frees everything it holds once the writer has written every entry it handed over.
`scope_test`, `scope_services_test` and `out_of_memory_scope_test` hold it, the first also running the described
checks over all four definitions an opened scope answers, which call config's operations and secrets' `get` and read
paths, log's `write` and secrets' `set` and `remove` without calling them, and the last failing every allocation of
the open, the release and each operation of all four definitions; `scope_threads_test` calls a scope from two threads at
once.

Beside the four, a scope answers its plugin `spisor.session`, told of with the session above, and `spisor.http.2`
(`include/runtime/http.h`), made for that plugin alone and handed over with runtime's description of it, so a host program in any language binds it; no library
declares it and no function answers it. It sends a plugin's HTTPS requests, and its plain http ones to this machine,
through intisy/download, the one client every request in runtime takes. `open` refuses, before anything is sent, a url
whose origin (scheme, host and port, the scheme's own port standing in for none) is not the origin of one of the
plugin's `network` access entries of mode `connect`, its refusal naming the origin and the access entry to declare: a
`setting:<key>` target is the url that setting holds, or each text of the list it holds, read through the plugin's own
config at each `open` and each redirect, so a changed setting is honoured without a restart, and any other target is a
url itself. An entry whose setting is a list of records names the `member` each holds its url in, `{"kind": "network",
"mode": "connect", "target": "setting:endpoints", "member": "baseUrl"}`, so a plugin reaches exactly the origins the
user listed there and nothing else. A target counts only as an https url, as plain http to `localhost`, `127.0.0.1` or
`[::1]`, spelled so, or, in a setting alone, as plain http to an address of the private network (IPv4 10/8, 172.16/12,
192.168/16 and 169.254/16, IPv6 `fc00::/7` and `fe80::/10`) that the user set there themselves: neither a literal
target nor a default names one, and a name such as `nas.local` is https only, since it can lead elsewhere. A refusal
over a private address says that a default does not count. The four addresses where a cloud machine hands out its own
credentials (169.254.169.254, 169.254.170.2, `fd00:ec2::254` and `fd20:ce::254`) are refused by any scheme, listed or
not, and the refusal says why. A host in letters past ASCII is not turned into its `xn--` form, since a second
reading of it could differ from the one the request was written with; the refusal names the form to write. An item that
names no such url, holds no text there or is no record is left out and the rest count; a refusal then
names its place, such as `endpoints[2].baseUrl`, and never its value, which may hold a key.
A member that is no text, on an entry that is no `network` one of mode `connect` or `proxy`, or beside a target that
is no setting, is refused when the scope opens, as is a default that holds anything in a setting a member is named of,
since such an entry reaches what the user listed and nothing more. A setting an access entry of any kind names as its
`setting:<key>` target is the user's: the scope's `config.set` refuses it, and a record holding it or a key inside it,
naming the key, and its value is never read from the settings files the plugin can write, so a plugin cannot grant
itself a target; the user sets it through the host, which keeps it in the plugin's access store. A request through a
proxy is checked against its url, and the proxy's own origin must be declared too, in a setting as an http url
wherever it stands. A redirect is followed only to an origin the same check allows, through intisy/download's hop
check, so a target that redirects elsewhere is refused without that hop being contacted; none leads from https to
plain http. The request is copied before it is checked, and the copy is what is sent, so a caller rewriting its own
text while `open` runs changes nothing. Origins are read and compared by intisy/download's own reader, so the check
reads a url exactly as the transfer that sends it does; only a blank in the path of a url a setting holds is let pass,
since whoever sends that url writes it as `%20`, while a request's own url holds none. A request with an empty body
says so with `empty_body_sent`, since one of length 0 is sent as none. `open` answers once the response's head arrived, with its
status and the headers the request asked for by name; behind it one thread per response runs
`download_fetch_streamed`, handing each chunk over and waiting until `read` took it, so no more than one chunk is
held, and `read` answers NONE at the body's end. A plugin that hands an answer on whole reads `all_headers`, every
header the response sent with the repeats of a name in order, sets `redirects_answered` to be given a redirect itself
instead of what it leads to, and, for an answer that may be silent for long, names an idle limit alone, such as an hour;
which headers belong to one connection and are left out is said beside `all_headers`; a redirect's `Location` may hold a
login or a key, so it belongs in no log. The response is the head alone: its `body` is a handle of its own, which `read`
and `limited` take, so a host program whose binding copies an answer and releases it at once reads the body all the
same. The header's own text holds an example that reads a stream to its end or stops early. A request names a cancel
`open_cancel` made, and `cancel` on it stops that request from any thread at any point: an `open` waiting for its
head or for a place, a `read` waiting on the body and every later one answer REFUSED saying it was cancelled, and a
later `open` naming it is refused unsent. A cancel serves one request at a time, from its `open` until its body is released. `release_body`
never waits, so it may be called on a host program's event loop: it asks a transfer still running to stop, and the
transfer ends by itself and frees what is left. A thread that is over is joined by the next one to be over or by the
scope's release, so none outlives its scope and the library can be unloaded after it. A scope holds at most
`RUNTIME_HTTP_OPEN_RESPONSES` (256) bodies; one released counts until its transfer is over, and an `open` that finds
every place taken waits for those, at most until its request's deadline, which that wait counts into, and is refused
then or when none is ending. A process that may open no more files, which
macOS sets at 256 unless told otherwise, is told so with its limit; past about 340 open answers over all its scopes a
process on macOS is refused without that reason, since the libcurl it ships waits on no file numbered 1024 or higher.
An answer whose headers pass 64 KiB is refused
naming that. A certificate the system refuses is told with what is wrong with it, and never counts as a route's failure;
a proxy that failed is told with its address, never its login, and where it is named, but for one a route chose, whose
address stays with the route plugin (`http_fault.c`). A chunk left untaken holds its transfer no
longer than the request's deadline or idle limit, after which the transfer is cut off, so a plugin cannot keep threads
and connections past its own limits. The scope's release ends every transfer still running and waits until the last is
over; a body the plugin still holds keeps a reference to the scope, answers every read REFUSED, and is freed whole at
its own release. Every operation of every service a scope answers, config, secrets, paths, log, `spisor.session` and
`spisor.http.2` alike, counts itself into the scope and out again, and the
scope's release, once it has ended every transfer, waits until every call already running has left before it frees
anything; a call started after the release began answers REFUSED. Every answer and refusal such an operation fills with
storage holds a reference on the scope, and its release drops it, so the scope and the definitions its answers are
released through live until the last answer is
released; the scope's release waits for running calls, never for answers. A refusal names a url's origin alone:
runtime words every transfer refusal itself from intisy/download's outcome, since download's own text names the url's
path too. `scope_http_test` holds it against loopback servers over the download library's plain-http test hook, never
the internet, `scope_endpoints_test` holds the member and plain http rules against the download library as it ships,
and `out_of_memory_scope_test` fails every allocation of a refused `open` and of a scope opened, read through and
released.

Three things a plugin says where its user lists a url, and `spisor.http.2` answers what it needs for the second. **Every origin
listed receives the key the plugin has for it, and every request.** **`travels_in_clear`** answers for one url whether
other devices in the user's network can read what is sent there, key included, which holds for plain http to a private
address alone, and `clear_note` answers what the user is told of such a url. **A server on this machine is written
`127.0.0.1`, not `localhost`**: that name leads to `[::1]` first, where another program can hold the same port and be
handed the key.

**A saved url that travels in clear is told of wherever it is saved or shown, in one wording**
(`runtime/src/access_note.c`): others in this network can read the prompts and the key, and in another network the
same address is another machine, which then receives them. A set through `config` answers it as its `note`, and
`config.note` answers it for a setting as it stands, so the interface shows it beside the field and after a save, a
command line prints it, and a plugin's `clear_note` answers the same text for one url. It names each url by its place,
such as `endpoints[1].baseUrl`, never by its text, and tells only of what the user saved in a setting a `network`
entry of mode `connect` names. The interface has no part of this yet: it has to ask `config.note` for each field and
show a set's `note`.

A request to this machine, whatever its scheme, is never handed to a route plugin, nor is one in clear to the private
network: a proxy could only carry it elsewhere, and it goes straight to its address. An https one still leaves through
the proxy the user's system or environment names for it, if one is. So that nothing passes a route by, a redirect from
such a request to anywhere a route would be asked for is refused while one is registered.

Every write of a setting, the scope's `set`, `config.set`, `settings.set` and the interface's settings view through
`config.set`, goes through one function, `runtime_config_set_value`, which checks every declared setting the write
reaches (the key itself, one it lies inside, or one inside it) in the layer's tree as it would be written: null is
always stored, and any other value must have its type's JSON shape (text for `text`, `secret` and `path`, a number, a
boolean for `toggle`, one of `choices`, a list of `choices` without repeats, a list of texts, a record of texts, and any
value for `structured`) and its `shape`. A refusal names the key written, the setting, its type, the place inside the
value, such as `prime[0].model`, what was expected there and what was found, and nothing is written. A secret still goes
to the secrets store and must be text. A file edited by hand is not checked, so every reader still checks what it
reads. `config`'s declarations carry `choices` and `shape` beside the type and layer, and a declaration whose type,
choices or shape a manifest's check would refuse is refused as malformed.

**A setting declared `remembered` is told from one that was never set once it is lost**, as when its file is deleted,
for a plugin to which the difference matters. The same function notes that it holds something, anything but null or a
list or record of nothing but such, as `remembered.<plugin>.<setting>` in the ecosystem settings of each layer that
holds it, whatever the other one holds: whoever shares the value shares the note, and the note is in another file. It is
written before the value and taken away once nothing is held any more, so a write cut short leaves a loss the user is
told of, never one nobody notices. A set that reaches such a setting is refused whole while a file it reads for this is
damaged. Where the note cannot be written after the value, the value stays and the set's `note` says so. A launch notes the front
door's setting it reads, however it was stored, and warns of its loss. While a layer's
note stands and that layer holds nothing, or the note cannot be read, `config`'s `note` says so to whoever shows the
setting and `spisor.session`'s `setting` answers the plugin `unread`, `is_lost` telling a loss from a damaged file for
one that has words of its own for it. Where only the application's own value is lost, the portable one applies and the
plugin is answered it; a launch and `note` tell the user so, `is_lost` too. A caller of `config` that hands no
declarations keeps no note. A manifest is refused that declares `remembered` as anything but true or false, on a secret,
on a setting with a default, which would hide the loss, on a setting that holds an access target among others, or on two
settings of which one lies in the other.

A host opens a screen by calling `ui.plan` in rounds, answering the calls each names through its own engine, and
`ui.render` once a plan names none; `ui.plan` refuses a seventeenth round, so a screen whose bindings chain deeper
than 16 is never rendered. `ui.action` answers the call a declared action makes, its arguments the declared
argument, then the input, then the row's `item` and `items`, and refuses an action the manifest does not declare.

An action may declare what it takes in its manifest's `inputs`, `{"endpoint": {"type": "text"}, "key": {"type":
"secret", "label": "API key"}}`, each of the type `text`, `secret`, `choice`, one of the texts its `choices` list, or
`list`, texts which a text given for it parts at its commas; `help` says in a few words what to type. Any other type is
refused, so a misspelt `secret` is never read as text, and an action that declares its inputs is given no other. Each is needed unless it declares
`"optional": true` or the action's own `call.argument` holds it, and a run that lacks one is refused naming it; an empty
text and a blank secret count as lacking. An input with `"asked": true` is one the action's own answer asks for when it
needs it, see below: it may be left out too, and an interface shows it only once it was asked for. A **secret** never stands on a command line, which every program of the same
user can read:

- `spisor-host action ... --input key=...` is refused without repeating the value, and `hosts.layer_start` refuses an
  ACTION input that holds a secret, so no caller puts one on a layer's command line.
- `spisor-host action` checks the texts of `--input` before it asks for a secret or reads one.
- In a terminal it asks for each secret by its label and shows nothing of what is typed. Line breaks before the secret
  are passed over, and a blank answer is asked for again unless the secret is optional. What still arrives until nothing
  came for 300 ms is read and dropped, so no part of a paste reaches the shell, and when that was more than line ends
  and blanks, nothing is taken and the command says so. Nor is anything taken when the question ends early, by a signal
  or the terminal's end, or for a control character or what is no UTF-8. After an end no program can act on, such as
  SIGKILL, `stty sane` has a POSIX terminal show typing again.
- Otherwise it reads standard input to its end, a line for each secret in the order declared, the last one taking
  everything left, so one of several lines stands last. The line end after each is dropped, a byte order mark at the
  start too, and an empty one is refused unless it is optional. The terminal of MSYS or Cygwin that hands Windows
  programs a pipe shows what is typed whatever a program asks, so it is refused with the terminals that work.
- `processes.run_action` takes the whole input in memory, as an interface has it, and splits the secrets off itself.
- The run is handed its secrets as its standard input, already filled and ended when it starts (`runtime/src/secret_pipe.h`):
  an anonymous pipe on Windows and a pair of sockets elsewhere, since Linux lets a user's every process open a pipe
  through `/proc` and never a socket. All of them take at most 64 KiB. `weivel.host`'s `start` reads them there and
  refuses a run of such an action that was handed none. No file and no environment variable holds one.
- A secret of 8 characters or more is replaced by `<name>` in what the run writes through `weivel.log`, in why its action
  failed, and in the `failure` `run_action` answers, the longest first; a `failure` whose beginning was cut off inside a
  secret loses the rest of that secret too. What a plugin prints itself, or answers as its result, is its own.

An action that declares no `inputs` may still be given one by `--input`. When its name ends in `key`, `token`, `secret`,
`password`, `passwd`, `passphrase` or `credential`, the command warns on stderr that the value stood on the command line
and goes on, since only the plugin knows whether it is a secret.

**What an action says of itself to an interface**, beside its `label`, `inputs` and `call`, each left out when it does not
apply and refused with the manifest when it has another shape:

| member | means |
| --- | --- |
| `confirm` | the question the user answers with yes before the action runs |
| `tone` | `danger` for an action that destroys something |
| `answers` | `items` for the one action that lists what the plugin manages, such as its accounts |
| `item` | the input that takes the id of the listed item the action runs on, so it is offered at each item and not on its own |
| `states` | the states of an item it is offered for, every state when left out |
| `ready` | what a user can pick instead of typing the inputs: `{"file", "input"}`, see below |
| `setting` | the user's change of one of the plugin's settings, a list of records: `{"key", "add": {<member>: <input>}}` puts a record made of the inputs at its end, `{"key", "remove": {<member>: <input>}}` takes the records with those members out; an `add` may not take the `item`, whose id is the plugin's own word. `"until": {"input", "key"}` beside an `add` has the record stand in the setting `key` instead while that input is missing, for the run alone, so an action can ask about an address before anything is added. One run of a plugin asks at a time, and what a killed one left there goes with the next run of any of its actions |

`setting` is there because a plugin may not write a setting that names what it may reach (an access setting): the change
is made by `run_action` and by `spisor-host action`, on the word of the user who runs the action, before its call. An
`add` is refused when the list holds a record with the same first member already, letter case aside, and is taken back
when the call fails or answers a question, so an endpoint whose key was refused or that is only half described is not left
behind; a `remove` is refused when it finds none. No
input that is a secret may be named in it.

**What is ready to pick.** `ready` names a JSON file beside the manifest, a plain file name, whose member `ready` is a list
of entries, and the input that takes the picked one's `id`:

| member of an entry | means |
| --- | --- |
| `id`, `label` | what the input is given, and what the entry is called |
| `said` | a few words beside its name in a list |
| `notes` | texts the user is shown before giving anything |
| `link` | `{"label", "url"}`, a page that helps, such as where a key is made |
| `input` | what the action's other inputs are, no secret among them; one the user gives counts instead |
| `record` | what the record the action's `setting` adds holds beside the inputs |
| `withoutInputs` | inputs the entry has no use for, which an interface does not ask for |

`run_action`, `action_reach` and `spisor-host action` fill the inputs in from it, so `--input service=quark` is enough on a
command line, and a pick that is not in the file is refused. Any further member is the plugin's own. The file is read with the
manifest wherever an action runs or is shown; `ui.session` hands it out as `entries` in the action's `ready`. A wrong file
takes the entries away and nothing else: `problem` stands there instead, and a pick is refused with it.
`spisor-host catalog build` ships it with the plugin and copies `{"action", "id", "label", "said"?}` of each entry
to the catalog item's `ready`, so an interface offers it before the plugin is fetched, and starts nothing for it.

A setting's declaration takes `"advanced": true` for one few users ever need, which an interface shows below the others.

An address to add that no request could go to is refused first, as `spisor.http.2` would refuse it. A change of an access setting
needs the user's word for the very address: `action_reach` answers what a run would let the
plugin reach, or no longer reach, and changes nothing; the interface shows it and hands it back as `approved_reach`, and
`run_action` refuses such a change without it, or with another. `spisor-host action` asks on a terminal, and takes
`--allow <address>` without one.

An action that `answers` items answers `{"items": [...], "provider"?, "models"?: [{"id", "name"?, "item"?}]}`. An item is `{"id",
"label"?, "state", "said"?, "until"?, "fix"?}`: `state` is `ready`, `limited`, `paused`, `problem` or `unused`, `said` one
sentence that claims no more than the plugin knows, `until` when a limit ends, in milliseconds since the Unix epoch, and
`fix` what the user can do about it. `models` are the models it offers, `item` the one that serves such a model, and `provider` the name it offers them under, as
a model map names both. An action that needs one more thing answers `{"ask": {"input", "say", "url"?, "choices"?}}`: an interface
shows `say` and `url`, asks for that input and runs the action again with it added, which is how a sign-in by a pasted
code goes. An action whose inputs may all be left out runs without a form, and asks this way for what it then lacks. `choices` are
`{"value", "label", "said"?, "marked"?}`: the user picks one, or for a `list` as many as they like, the marked ones picked
to begin with, and the input is given the `value` of each as it stands, which may be a record. For a `list` they may still
type others.

An interface reads an action's `inputs` from the plugin's description `ui.session` answers: it asks for each before it
runs the action, masks one of type `secret`, keeps it in no history, screen or file, and hands it to `run_action` alone.
A host whose registration records its own start takes every input on its command line, so an action that takes
a secret is refused there.
`ui.session` answers everything an interface draws a host's home from, so the interface reads no manifest and no
settings file: given the places and a loader id, or none for spisor-host's own, the plugins that host's settings
enable with a version the cache holds, each with its manifest checked as its scope checks it and the
`runtime_config_plugin` its settings are read and written through, the host's `ui` settings, the three groups
`ui.plugin_list` takes (the plugins, every other catalog plugin with a version cached at the newest there, every
catalog plugin with none), the `problems`, and the catalog sources they were read from. A plugin the home cannot draw
(enabled with no version installed, a version the cache's locate cannot run, a manifest its scope refuses) is left out
and listed under `problems` with its detail, naming its manifest, and a fix, as are sources none of which yields a
catalog, so one broken plugin never blanks the home. For a loader it answers what that loader's `host.json` says of its
application: its name, the capability its providers provide (the only one its front door consumes, where the loader
names none), and the front door's setting that maps the models it asks
for, with their names, and what its `application.proxy.ownLogin.label` calls the application's own login, which an
interface offers as a target beside the providers' models. A row of a plugin that is not enabled holds the `displayName` and `provides` its catalog states,
which `spisor-host catalog build` copies from the plugin's manifest. A plugin the user switched off (`enabled` false) and
that is installed is a `detected` row with `switchedOff`, whatever a catalog lists, so an interface can offer to switch it
on. The application's own login is named only where the shape the front door declares for its model map takes
`{"ownLogin": true}`. It writes nothing, and refuses only as the host's start refuses,
for the host itself. `ui_session_test` and `out_of_memory_ui_session_test` hold it over a home `runtime-testing` lays
out.

### Bound from TypeScript and Java

`test/bindings/` proves that a language which cannot read a C header binds runtime from its descriptions alone,
through weivel's generic binding: no file translates a runtime header, and the tests name
`weivel_standard_host_plan.plugins` only as a string, the data a check is about. `bindings_typescript` and `bindings_java` load
the built `runtime` through weivel/typescript's and weivel/java's hosts, given the standard's check, over a home
`home.cmake` lays out with one installed plugin: `weivel.host`'s `start` answers its plan as nested structs,
`weivel.scope` opens that plugin's scope, and its `config` reads the plugin's settings back, one by one and all at
once; a copy of `weivel.host`'s description with one member moved by 8 bytes is refused by each binding naming the
member, and the same copy unmoved binds. `bindings_typescript_program` runs weivel/typescript's bundled host program
as a child process with `runtime` as its host library: a TypeScript plugin reads its own config through
`weivel.scope`, writes it out and answers its action, and in a second run a plugin whose manifest declares an
unknown settings layer is refused alone while the run carries on and exits 0. `bindings_typescript_cost` and
`bindings_java_cost` print a `spisor-bindings-measurement` line, the median time of a scoped `config.get` beside the
binding's own echo benchmark, which nothing judges (call 10); every such `get` reads the plugin's settings files
afresh, so it costs a file read where echo costs a copy.

`host_crossing_proof_test` and `host_crossing_reopen_test` run the same package's program as the front door's layer
beside weivel/c's, staged by the shipped `typescript-host` script, and the wire's addon is built into the package for
them. A TypeScript consumer calls a C provider through one `spisor-host launch`, over the contract `crossing.words`,
which `host/test/crossing/` declares in a library that publishes it and implements nothing; the fixture catalog lists
that library as `forebay-library`, the one id an install hints every language host with. The proof covers a call, a
refusal, a stream read to its end, one released half way, a cancel crossing while a read of its stream waits, the
provider's process killed during a read, and a stop that leaves no layer, socket or pipe. The reopen test launches
while layers of the session before still live: closed a moment ago, or one of them killed.

weivel/typescript and weivel/java come from `siblings/typescript` and `siblings/java` at the commits `repo.json`
pins, or from `SPISOR_WEIVEL_TYPESCRIPT_DIR` and `SPISOR_WEIVEL_JAVA_DIR`, and are built into the build tree, never
into the checkout: the package's dependencies installed with `npm ci` and its sources compiled beside them, and the
jar built by the checkout's own Gradle wrapper into `test/bindings/weivel-java`. The TypeScript tests need the node
weivel/typescript's `engines` names and npm on the `PATH`, and the Java tests a JDK of release 22 or later at
`SPISOR_BINDINGS_JAVA_HOME`, which defaults to `JAVA_HOME`. Without them, without a checkout, on a sanitized build
or on a 32-bit platform each test is registered as skipped, saying why, and so are the Java tests when the weivel/java
checkout is built against another weivel/standard than the one `repo.json` pins, since its binding would refuse a
description kind that standard added. Nothing under `test/bindings/` is linked
into, staged beside or installed with any shipped artifact.
`install_pins_test` fails when the tree this repository's `repo.json` describes carries one repository at more than
one commit, so every binary an install carries builds from one commit of each: one library, one forebay-library, one
weivel core and standard. The rule is scoped to what an install ships: every checkout `repo.json` pins, at any path,
and the `core` and `standard` each weivel language host it pins (`siblings/typescript`, `siblings/rust`) names in its
own `repo.json`, which is what that host carries, and what a pin's `nested` names, at the commit that dependency's own
`repo.json` has for it. A `nested` name through a second repository (`forebay-library/library`) needs that one named
there too, so its `repo.json` is on disk. A sibling's other pins are its own tests' checkouts and are not
read: weivel/c, weivel/java and weivel/standard each pin a core their own tests run against, naula pins its own
conformance kit, and a plugin pins the forebay-library its own tests load, none of which an install builds.
`cmake/check_install_pins.cmake` is the check; any repository that assembles an install runs it over its own root:
`forebay-library` does, and each loader does over the whole install it carries.

### The pages

`pages.0` answers the pages every program shows alike in its terminal: the plugins of one host, and one plugin with its
settings and actions (`runtime/src/pages/`). It draws nothing itself. A program opens the terminal, hands the writer it was
given and a prefix to `open`, and passes every page whose name begins with the prefix on to the table it is answered.
`<prefix>plugins` and `<prefix>plugin/<id>` are for the program to open.

- **A page says only what is known.** Settings that cannot be read are said to be so, with what to do, and never shown as
  nothing chosen. Of a secret the field says "Saved" or "Not set" and never the value: the credential store is asked for the
  names of its entries alone, which no keychain asks its user about, and what the secrets file holds is overwritten as soon as
  its names are read. Left empty a saved one stays, whatever was typed before; taking it out is a row of its own.
- **Every row says what its keys do.** Enter is named on each that can be chosen. In the list of plugins `o` switches one on,
  `f` one off and `i` installs one, each on the row where it can be done, and each leads to its question. No key does anything
  on a row that does not name it: the cursor goes on to the next row when its own goes away.
- **Saving goes on past a field that is refused.** Each refused one is named and keeps what was typed.
- **An action runs as `processes.run_action` runs it**, on a thread of its own, and leaving its page stops it with all it
  started. Before one runs that asks for a confirmation, or that changes what the plugin may reach, the user is asked, the
  harmless answer first. A yes counts for one run, and for nothing the question did not name.
- **What a plugin wants to access is asked before it is on**, the harmless answer first. The question names the version that
  would run once the plugin is on, as a start resolves it: a newer one that lies in the cache already is the one asked about.
  One that is only on offer is fetched into the cache first, since no catalog lists what a plugin wants to access, and the
  record of an install keeps a sweep away from it until the question is answered. It gets its completion marker only after
  the yes, so no start of any host runs it before, and a no removes what was fetched.
- **A yes is for that version and its files.** They are what is installed and switched on, told by `runtime_content_of`. When
  the files changed, the settings pin another version, or another one would run by then, nothing is switched on and the user is
  asked anew. That is looked at after the last download, and once more under the lock the settings are written in. A newer
  version that is only listed by then is not taken. An update that comes later and wants more access is not asked about here.
- **What still loads can be stopped**, by its row "Stop", by leaving the page and by `close`: nothing is switched on, and
  nothing that was fetched is left of a version that was not whole yet. Once an install has begun to put a version in use it
  is finished, for that is short. Until it has ended its page offers no second one, and what came of it is told on whichever
  page is seen next. When the settings have the plugin on and the agreed version was whole before the stop, it runs from the
  next start, and the page says so.
- **Nothing waits for another program without a limit, and no page waits at all.** What a page writes, a switch, a save or the
  taking back of what was fetched, it tries at once. Where another program holds the lock a run goes on trying beside the
  page, which says so. Leaving the page does not stop a switch or a save, since the user said to do it; what came of it is told
  on whichever page is seen next.
- **A lock is waited for five seconds.** One that is not let go by then refuses the install, the switch, the action or the
  setting that needs it, each field of a save having the time for itself. The page names the program that holds it and its
  process, where that one noted itself in the lock's file with the time it started, as every program built on this library
  does; a note whose process is not running any more is no name. Where the program itself holds it, it says so, and tells
  nobody to close it. A stop ends the wait at once.
- **An install takes the lock of the registry and that of the settings before it changes anything**, and looks at what was
  agreed to under them, so no lock leaves it half done. Settings that then cannot be written leave the plugin in use but not
  on, and the page says why.
- **What is taken back has five seconds of its own**, which no stop ends. The files of a no that another program kept in the
  cache go with the next no to that version or with `close`, else with a sweep. The right an action was given for its run, which
  could not be taken out of the settings after it, is told with the setting it stands in, on whichever page is seen next when
  the action's own was left.
- **What came of left pages is told together**, a line for each, below what the page seen says itself. While that page waits for
  something of its own, it is told once that ended.
- **`close` waits five seconds at most** for all it still writes and takes back together. A save or a switch that waits longer
  is given up.
- **What no page told when the pages are closed is told by the next ones of that host**: a save or a switch that was given up, a
  right an action could not take back, an install that failed or runs all the same. It is kept in
  `<state>/hosts/<id>/untold/`, a file for each closing (`runtime/src/pages/untold.h`), without a secret and without anything
  the user typed. The first page any program shows of the host tells it, and then it is gone. What went as the user said is not
  kept, nor anything of a host that was removed meanwhile, and where that folder cannot be written it is lost.
- **Every yes or no looks alike**, on a program's own pages too: `ask` tells the question, `offer_answers` the two rows, the
  harmless one first, and `read_answer` says what a key on them means. The program keeps its page and says what it likes
  between the two.
- A plugin's page goes by the name the catalog lists it under, and its settings by the id its manifest says.
- `<prefix>plugin/<id>` opens for a plugin that is off or on offer too, so a program can send its user there and has its own
  page told again after.
- `close` stops every action and everything that still loads, and waits for each to end. An action that was stopped has the
  five seconds to take back what it was given.

### The places

`places.resolve` answers four places for the OS, and where a host's PATH entries go, from the user's home and an
`environment` the host passes (it reads no process state). Without a `home` argument the user's home is derived from that
environment (`USERPROFILE` on Windows, else `HOME`) and answered as `home`. An override is used only when it is a non-empty absolute path
and is ignored otherwise.

| place | Windows | macOS | Linux |
|---|---|---|---|
| portable (`SPISOR_HOME`) | `%USERPROFILE%\.spisor` | `~/.spisor` | `~/.spisor` |
| machine state (`SPISOR_STATE`) | `%LOCALAPPDATA%\spisor` | `~/Library/Application Support/spisor` | `$XDG_STATE_HOME/spisor`, else `~/.local/state/spisor` |
| cache (`SPISOR_CACHE`) | `%LOCALAPPDATA%\spisor\cache` | `~/Library/Caches/spisor` | `$XDG_CACHE_HOME/spisor`, else `~/.cache/spisor` |
| secrets file (`SPISOR_SECRETS`, a directory) | `<machine state>/secrets.json` | same | same |
| PATH entries (`SPISOR_PATH_ENTRIES`, a directory) | the user's `Path` under `HKCU\Environment` | the shell profiles in the home | same as macOS |

Windows has no guessed default: without a usable `LOCALAPPDATA` the machine state and cache cannot
be placed, so it is refused unless overrides cover the places that need it. `SPISOR_SECRETS` also
forces the file store (`forceFileStore`). `SPISOR_PATH_ENTRIES` names an existing folder that stands in for the
user's own PATH, so an install with every place given touches nothing of the user's: answered as `path_entries`
(`pathEntries`) by `places.resolve` and in `hosts.start`'s places, and NULL when it is not set, meaning the user's
own PATH. `commands` reads it from the environment
its call carries and records it on each `path-entry` as its `place`. Unlike the other overrides, `commands` never
passes over one that is set but unusable: an empty or relative value, a missing folder or something that is not a
folder is refused, the message naming the variable and its value, since passing it over would write the user's own
PATH, the one thing a caller setting it means to keep untouched. A call that does not set it uses the place a host
of the same state already recorded the shims folder's `path-entry` in, the call's own host first, and the user's own
PATH only when no host did: a state installed into a place stays there, so a later start or session-start hook
started without the install's environment never writes the user's PATH. Moving such a state to the user's own PATH
means removing its hosts and installing again without the variable.

### The host registry

`registry` keeps one record per installed host in the machine state place, `<state>/hosts/<id>.json`,
written with the atomic replacement, so two hosts registering at once never contend for one file. The
host's own files live in `<state>/hosts/<id>/` and `<cache>/hosts/<id>/`. A host id is a portable path
segment, trimmed as it is, else the call is refused.

A registration is `{ id, kind: "host", version, home, application?, provenance, requiresCommand,
start?, label?, closing?, frontDoor?, requires?, servesInside?, commands, changes }`, `home` being an absolute path,
without which `register_host` and `hosts.register_host` refuse it, and `start` being `{ runtime, entry }`: the language runtime the host needs
(`javascript`, `jvm` or `native`) and its entry, a relative path inside its installed bundle, which is
what an action of a host that runs its plugins itself is started through. The five after it are what the host's own
`host.json` says for others to read: `label`, what its application is called; `closing`, the sentence that asks the user
to close what keeps an install waiting; `frontDoor`, the plugin its application talks to; `requires`, the plugins it cannot
run without beside that; and `servesInside`, true when the front door runs in a process of the application. A host with a
`frontDoor` or a `requires`, even an empty one, runs a session of plugins. For a loader that is only a `host.json` with a
standard, install fills them from its `application` and its `plugins`, the first being the front door. `register_host`
replaces `version`, `home`, `application`, `provenance`, `requiresCommand` and `start` and keeps the stored `commands` and `changes`, which the services that record them own,
so a host may call it on every start. The five stay as well: no program says or reads them through a service, since who
reads the `host.json`, or the standard, writes them, and always all five.
`hosts.register_host` is what a host calls on every start: it keeps the provenance its first start
recorded, decided under the registry lock, then requests its commands. `get` answers the registration, or NONE for an unknown
host. `list` answers every host sorted by id with an `orphan` flag, set when `provenance.location` no
longer exists, plus the ids of registrations it could not read in `unreadable`. `forget` deletes the
registration and the host's two folders, and is refused while a change in `changes` is not marked
`"reversed": true`. A registration that exists but cannot be read is reported and never overwritten.

A provenance is `{ method, version, location, os, architecture, installedAt, ... }`, every named
member a non-empty string and kept whole with any further members the host adds: `method` is how
the host was installed (`npm`, `winget`, `forebay-installer`), `version` the version that method
installed, `location` the absolute path it lives at, `os` and `architecture` the platform it was
installed for, and `installedAt` when, as an ISO 8601 UTC timestamp, `YYYY-MM-DDTHH:MM:SS` with an
optional fraction and a closing `Z`, which is what JavaScript's `toISOString` writes. Only that
shape is checked, not the calendar.

### The change record

Everything a host changes outside its own folders goes through `changes.apply`, so removing it can
replay the record and leave the machine as it was, even once the host's binary is gone. Each entry
in `changes` is `{ sequence, kind, state, reversed, ... }`. Every path in it is absolute and stored
normalized (one separator form, no trailing separator), and two paths name one target when they are
equal so, ignoring ASCII case on Windows:

| kind | the change carries | the record keeps | reversal |
|---|---|---|---|
| `file` | `path`, `content` or `source` (an absolute file whose bytes are copied), `executable`?, `isLock`? (a lock file; only the runtime names one) | `path`, `digest` of the bytes, `executable`?, `isLock`?, and while it is rewritten `writing`, the digest of the new ones | deletes what stands at `path`, a link itself and never its target; a directory there, or a file whose content the user changed, is left and reported; a lock file goes only while the reversal holds its lock, and a link in its place stays and is reported in `drifted` |
| `moved-file` | `path`, `aside`, `stays` (optional) | `path`, `aside`, `stays` | moves the file back from `aside`; when another file stands at `path` by then, or the record `stays`, it is left aside and reported. Only `commands` makes one |
| `directory` | `path` | `path` | removes it only once empty; one still holding something is left and reported |
| `json-key` | `file`, `key` (array of strings), `value`, `create`?, `lock`? (the lock file every other writer of `file` takes; only the runtime names one) | `file`, `key`, `value`, `lock`?, `previous` or `createdFrom`, `replaced` (the text of the value replaced) at `spliceAt`, `writtenLength`, `beforeDigest` and `after` (digests of the file before and after), `created`? | a file still exactly as written gets the replaced text back where that gives the bytes of `beforeDigest`, or is deleted when it was created and no link stands in its place; otherwise, while the key still holds `value`, only its own bytes are undone in place: `previous` is put back as the file held it, or the key goes with each object it created that is left empty; a key no longer holding `value` is left and reported in `drifted`, and one whose object the user replaced by another value is gone already. A link is never deleted: what it leads to is edited |
| `profile-line` | `file`, `line`, `create`? | `file`, `line`, `separated`, `created`? | removes the exact line, and the newline added before it; a file it created is deleted once nothing else is left in it, unless a link stands in its place |
| `path-entry` | `directory`, `home`, `shell`?, `place`? | Windows: `directory`, `home`, `place`?, `entry`, `separated`, `created`; POSIX: `directory`, `home`, `place`?, and a `profile-line` child per profile | Windows: removes the exact entry it added to the `Path` it went to, and the value or file when it created it; POSIX: its children do |

A `json-key` edits its file in place, which may hold `//` and `/* */` comments and a comma after a last member or element:
every byte it does not own is kept, a comment too unless it stands inside the value replaced, a present key has only
its value's bytes replaced, and a missing one is added as the last member of its object (inside any
objects it has to create) in that object's own indentation, line ending and spacing, or compact on
one line when the object is on one line or nothing in the file shows a style. A `file` is refused
over anything that already exists, a `json-key` over a file that is not a readable JSON object or
is missing unless it asks to `create` it (made as `JSON.stringify(document, null, 2)` and a newline), a `profile-line` over a missing file unless it asks to `create` it, and a kind runtime does not know
is refused before anything is written. A `directory` or `profile-line` the user already has, a link to a
folder in the place of a `directory`, or a `json-key` already holding its value, is not recorded (`recorded: false`). Exactly three kinds are
reference-counted across every registration: `profile-line`, `directory` and `path-entry`. One held
by another unreversed record, of this host or another, is recorded again and stays until the last
holder is reversed; a registration that cannot be read counts as a holder. A `json-key` and a `file`
are not: each record is undone on its own. A change this host
already holds unreversed (a `file` at the same path, a `json-key` setting the same value at the same
key, or the same target of a shared kind) is answered with that record's sequence and `recorded:
false`, and nothing is recorded, so a host may apply its changes on every start. A `file` asked
for again with different content is rewritten in place under the same record (created again if it
is gone, refused if a directory or link stands there) and answered the same way.

`changes.settle` makes a host's whole entry in an application what a list of changes says: all of them stand or none
does, a file rewritten on the way getting its earlier bytes back, and the registration its earlier content. It then
takes back what the host recorded at or beneath `root`, the folder that belongs to the entry alone, and the list no
longer names, a setting of its own as well as a file, and answers in `left` what stays there, with the reason and what
to do: what the user changed, and what could not be deleted. A folder or file of the entry the user deleted is written
anew, so starting or installing again brings the whole entry back; who wants it gone removes the host. A file they
changed stays theirs until the entry asks for other content, and is then kept beside it. Where undoing a refused entry
fails, the refusal names what stays written, the record says no more than what is on the disk, and the next one puts
it right. Without a `root` nothing is taken back. An install writes a loader's entry through the same code.

`changes.look` takes the same argument and writes nothing: it answers whether `settle` could make the changes as the disk
stands, with the reason and the fix `settle` would refuse with, also for a host that is not registered yet. What only
shows in writing it cannot know, a file that cannot be written or a full disk.

#### An entry from one version to the next

Two rules stand above everything below. **Text the user wrote is never gone without a word**: it stays where it is, or
it is kept and named. **What the record says is what lies on the disk**, after an entry that stands, after one that
was refused, and after the first one that follows a process stopped anywhere in between. The one exception is what
lies outside `root` and the entry no longer wants: nothing tells it from what a plugin recorded under the same id, and
its drive may only not be connected, so it stays recorded until the host is removed.

**A path is of one kind for good**: a file the host writes whole, a file it sets members of (`json-key`), a file it
puts lines into (`profile-line`), or a folder. An entry that wants two kinds at one path, one file written twice, one
member set to two values or a member and one that lies in it is refused before anything is written, and so is one that
wants another kind than the version before left there; the refusal names the path. The way is another path, or
removing the host first. The reason: whatever turned one kind into another would have to throw away or take over text
the user may have written there in between. What a loader sets in a file of its own it writes into the whole file.

What becomes of a path is decided in one place, `runtime/src/entry_places.c`, by what the version before had there,
what this one wants, and what lies on the disk. *As left* means the bytes the host wrote, or for a folder nothing in
it that no record names. A link counts as changed, and so does a file for members that is no JSON object any more.
What is gone is made anew, what was changed stays: who wants a part of an entry gone for good removes the host. "Goes"
and "made" are said of the disk and of the record alike.

| before | now | as left | changed by the user | deleted by the user |
|---|---|---|---|---|
| nothing | a file | made; refused where another stands | | |
| nothing | a member or line | set, what else is in the file stays; a missing file is made with `create`, else refused | | |
| nothing | a folder | made; one that stands is the user's and not recorded, nor is a link that leads to one; refused over a file | | |
| a file | nothing | goes | stays and is named | the record goes |
| a file | the same | stays | stays, theirs | made anew |
| a file | other content | written over | theirs is kept beside it as `<name>.yours` and named, then written over; a link of theirs in its place is named and left alone, and so is what it points to | made anew |
| a member or line | nothing | goes, with the file once nothing else is in one made for it | the same; a value they set there themselves stays | a value of theirs that was replaced is put back, else the record goes |
| a member or line | the same | stays | another value stays, theirs | set anew; when the whole file is gone, made anew with `create`, else nothing |
| a member | another value | set | set; a value they set there themselves is named once, without the value, and kept in the record as `previous`, which is put back when ours goes | as above |
| a folder | nothing | goes | stays and is named | the record goes |
| a folder | the same | stays | stays | made anew |
| any | another kind | refused | refused | refused |

*Nothing now* is looked at only beneath `root`. *Refused* means the whole entry, which is then as it was, record and
disk. *Named* means listed in `left`, at each settle until it is gone, and what is kept beside a file as long as the
entry has that file. The same entry again changes neither record nor disk. A `file` keeps the rights the user gave it
on POSIX, but for the right to run it once an entry asks for another `executable` than the last.

**What a user meets.** A setting of ours they take out of an application's file is put back the next time the loader
is installed or updated. To switch it off they give it another value, which stays until a version of the loader sets
another one itself; that one replaces theirs and says so. Or they remove the host, which puts back what stood there
before it. Removing it leaves and names a file they changed.

A stop is found from the record: a change is noted `pending` before it is made or reversed, a rewrite notes the digest
of what it writes as `writing`, and the next settle goes by what is on the disk. It also deletes what a stopped
process left beside a file it was replacing. `changes_settle_test` in `runtime/test` walks the table, and
`changes_invented_test` runs invented versions, edits, deletions and stops against the two rules, from a seed it
prints when it fails.

A `path-entry` puts `directory` on the user's PATH, or, with a `place`, on the PATH that folder stands for. On
Windows it is one entry of the `Path` value under `HKCU\Environment`, read unexpanded and written back with its type
(`REG_EXPAND_SZ` when the value is created), followed by a `WM_SETTINGCHANGE` broadcast; with a `place` it is one
entry of the same text kept as UTF-8 in `<place>/Path`, created when missing and deleted when the entry it added was
all it held, and nothing is broadcast. A directory already on that `Path` and held by no host is the user's, is not
recorded and is never removed. On POSIX it is recorded with one
`profile-line` child, `export PATH="<directory>:$PATH"`, for each of `<place or home>/.profile`, `.bashrc`,
`.zshrc` and `.zprofile` that exists, and for the login shell's profile, which is created when
missing: `.zprofile` when `shell` (the caller's `SHELL`) ends in `zsh` or the OS is macOS, otherwise
`.profile`. A created profile is recorded `created` and deleted on reversal only if nothing but the
line was in it; a record of a line another host holds inherits that host's `created`. Each child is
an entry of its own with `parent` set to the `path-entry`'s sequence, so it is reference-counted and
reversed like any other line. Applying it again adds children only for profiles without this host's
line, under the first apply's `path-entry`. A `path-entry` is reference-counted by its directory and its place, and on
POSIX its home too. A build with `SPISOR_PATH_ENTRY_TEST_HOOKS`, which every test links and the library never does,
refuses a Windows `path-entry` with no place, so no test can write the PATH of whoever runs it. A directory holding `;`, `%`, `"` (Windows) or `"`, `\`, `$`, `` ` ``, `:` (POSIX) is refused.

The entry is stored with `state: "pending"` before the disk is touched and marked `"applied"`
after; a pending entry found by the next call is completed when its effect is on the disk and
dropped otherwise. A sequence is never handed out twice: the registration keeps a `nextSequence`
counter, which `registry.register_host` carries over like `changes`. `reverse` stores `"reversed": true` (and `"drifted": true` for a drift) after
each change, so an interrupted removal resumes where it stopped and reverses nothing twice.
`reversed` counts the drifted entries too. A JSON file is rewritten as `JSON.stringify(value, null,
2)` with its original final newline.

Every read-modify-write of a registration (`registry.register_host`, `registry.forget`, `changes.apply`,
`changes.settle`, and each step of `changes.reverse`, from its holder check to its store) holds one OS file lock on
`<state>/hosts/.lock`, so two hosts racing on a shared line or directory, or a host registering while
another call records its change, never lose or orphan anything. The OS releases the lock when a
process exits, so a crash never leaves it held. A `commands` call holds it once for the whole call
and applies its changes under it, so it never takes it twice.

### Commands

A host's commands are shims in `<state>/bin`, recorded as `file` changes of that host. On POSIX
the shim is `<name>`, an `sh` script running `exec '<target>' '<argument>'... "$@"`, every word
single-quoted. On Windows it is `<name>.exe`, a copy of `runtime-launcher.exe`, beside `<name>.shim`,
UTF-8 lines: `spisor-shim 1`, the target's path, then each fixed argument. The launcher reads the
`.shim` next to its own path, refuses one without that first line, runs the target with the fixed
arguments quoted as `CommandLineToArgvW` reads them back and then its own arguments exactly as given,
and exits with the target's exit code. `arguments`, absent meaning none, are the fixed arguments a
command always passes before the caller's, so a target can be an interpreter and its script. It replaces a `.cmd` shim because `cmd.exe` reads a
batch file in the console's code page, which garbles a non-ASCII target. The launcher is built with
the library and found beside the module that holds it, so it ships beside `runtime.dll`. The first
command also records `<state>/bin` as a `directory` and a `path-entry` in the user's home, with the
call's `SHELL` and its place (`SPISOR_PATH_ENTRIES`, else the one the state already keeps `<state>/bin` in), so
removing the last host that has one takes the directory off PATH. Each command is an entry `{ name, requested, owner: "host" | "user", state: "active" | "deleted" }` in the
registration's `commands`; `requested` is `null` for a command the user added, which no host asked
for.

A name is held by an active command of any host, by anything already in `<state>/bin`, and by an
executable on the `PATH` the call carries, `<state>/bin` left out: on Windows `<directory>/<name>`
with an extension of `PATHEXT` (`.COM;.EXE;.BAT;.CMD` when it is absent) or `.PS1`, on POSIX an executable
`<directory>/<name>`. `request` refuses a held name, naming what holds it, and gives no other in its place: a host lists
several names, and one that is held is left out and said (`refusedCommands`) while the others are given, so a host asking
for `cc` where the C compiler is installed never shadows it. Only a host that requires a command and got none is refused.
A name held by a program on the `PATH` is taken over only with `take_over`, which its caller sets once the user approved
that one name; one held by another host's command never is. Where the shims come first on the `PATH`, on POSIX, the
program stays as it is. On Windows they come last, so each file that starts the name before them is moved to its own name
with `.before-spisor` after it, a `moved-file` change that removing the host reverses: every form of the program there
(`cc.cmd`, `cc.ps1` and the `cc` without an extension that Git Bash starts), and nothing behind the shims.
`runtime_command_files_ahead` answers these files, which is how `spisor-host install` names each before it asks. A program
that writes its file again answers the name again: the next install says so, and taking the name once more moves the newer
file aside too, to the first free of `.before-spisor-2`, `-3` and so on, as a change that `stays`. No file moved is ever
written over: removing the host puts back the one that was there first and names where each newer one lies.
`request`, `rename` and `add` refuse a call whose `environment` carries no `PATH` string (`Path` on
Windows matches too), since without one every name would look free.
A host asking again for a name it requested is answered with that entry as it stands, and its
shim is rewritten in place, under the record it already has, when the target or the arguments
changed, but the entry itself is never changed by a host: a name
the user renamed stays renamed, a command the user deleted stays deleted, and a command the user
added under the same name is never matched by a host's request. `rename`, `remove` and
`add` are the user's, mark the entry `owner: "user"`, and refuse a held name.
`remove` refuses the last active command of a host with `requiresCommand`; renaming it is allowed.
A name is a letter or digit followed by letters, digits, `-`, `_` or `.`, at most 64; a target is
an absolute path with no line break, and `arguments` an array of strings with none.

### Install

`install` decides; it runs nothing, and a host executes the steps it answers. `install.packages`
merges an item's package for each install method: the manifest's mappings first, then the item's
entry in `<portable>/packages.json`, whose mapping for a method replaces the manifest's for that
method only. A mapping is a package name or `{ name, options? }` and is answered in the object form;
an absent file adds nothing, and a file that is unreadable, not an object, or holding a mapping of
another shape is refused with a fix naming it.

`install.plan` turns the method the user chose into steps. `chosen` must be one of `methods`.
`marketplace`, fetching straight from a marketplace source, is built into every host: it is always
plannable and needs no package or provider. Any other method needs a package mapping and a provider:
when `chosen` is not in `installedProviders`, the first `catalog` entry whose `installMethod` is
`chosen` is installed first as an `install-provider` step, and none is a refusal naming the method.
The caller orders `catalog`, so earlier marketplaces take precedence.

`install.plugins` is what a row of an interface's Plugins screen installs: given the places, a host id, or none for
spisor-host, and plugin ids, it reads the catalog as that host's layers read it, with no source checked, stores each
plugin at the host's pin or the catalog's latest, adds it to the set in use, references it for that host and enables it
in that host's own application layer, so no other loader and no shared portable setting changes. The host of its
language comes with it only while the set holds none, with forebay-library, and with Node when it runs on JavaScript. A
plugin the catalog does not list, or whose language it lists no host for, is refused before anything is written, and so
is every one while the catalog lists newer hosts than the set holds. `install.ecosystem` stays the whole install: every
source checked, every application's loader installed, and plugins enabled in the portable layer every host reads.
`install_plugins_test` and `out_of_memory_install_plugins_test` hold it over an installed ecosystem with two loaders.

What an install writes in an application's own folder, by `install.plugins` or for the plugins a host requires, it
records as changes of that host (`runtime/src/own_settings.h`): the setting that enables each plugin, and
`config/settings.json`, `config/.settings.lock` and each folder it had to make for them. Removing the host takes them
back as every other change: a setting the user changed since stays and is named in `drifted`, a folder goes only when it
is empty, and what was there before, or what somebody else wrote, stays. Whoever writes these settings holds
`config/.settings.lock`, so the lock file is deleted only by one that holds it, and one that waited for it meanwhile
locks the file that is there then. While the registry lock is held, that lock is waited for 5 seconds at most to take
it; the install or the removal is refused after that and can be repeated. An install that enabled nothing also takes back
the lock file it made, and waits for whoever holds it by then 5 seconds in the undo and 5 more in the reversal behind
it, after which the file stays recorded and goes with the host. `own_settings_test` holds it.

### The portable layer

The portable place holds `settings.json` (the ecosystem settings, which `log.write` reads) and
`plugins/<manifest id>/config.json` per plugin, named by the manifest `id`, never `config.name`;
that folder is the plugin's `portable` path from `paths.resolve`, beside its `pluginCache` folder in
the cache place. `config` reads defaults, then the portable file, then the application file, later
winning and objects merging key by key. `config.set` writes the application file unless `layer` is `"portable"`, or,
when no `layer` is given, unless the key is declared: a declared key goes to the layer its declaration names, and to the
portable one when it names none. A host with no portable layer omits `portable` and a portable write is refused. An
unreadable file is never overwritten, and a write through a symlinked portable file changes the target and leaves the
link.

### Secrets and their stores

A secret is named `spisor/<plugin id>/<name>` in every store and in the file, and is a UTF-8 string
of at most 2,560,000 bytes on every OS (`RUNTIME_SECRET_VALUE_CAP_BYTES`); a longer one is refused
before either place is touched, and a hand-edited file entry over it is left in the file and skipped
by the move. `get` reads the file first, then the store: a file entry exists only when written
while the store refused, and every later successful store write empties the file, so a file value is
always newer, and a file-held secret causes no store access. Each time the store takes a value,
every secret in the file moves into it, written to the store before it leaves the file, so an
interruption never loses one. The file is owner-only, and a secrets file that is a symlink is never
written through: the set is refused and names `SPISOR_SECRETS`, which is how the file moves.
`forceFileStore` keeps every secret in the file and never touches the store.

- **Windows** (Credential Manager) holds about 2.5 KB per entry, so a longer value is split into
  generation-tagged chunk entries under their own root, `spisor-chunks/<plugin id>/<name>#<generation>#<n>`,
  and the base entry, written last, names the generation and count. A failed rewrite leaves the old
  value readable. 1000 chunks are the cap above.
- **macOS** keeps generic-password Keychain items under the service `spisor`.
- **Linux** loads libsecret at run time, so a machine without Secret Service falls back to the file
  instead of failing to load. Items carry the attributes `entry` and `owner` = `spisor`, and `list`
  searches by `owner`. A session bus of `autolaunch:` counts as no bus.

It is held to recorded answers in its own CI: `parity_test` lays out each case under `parity/cases`,
calls the built runtime through its definitions as a host does, and compares every answer and the
files it left with `parity/expected`, which holds basekit's answers with the rulings that depart from
basekit folded in.

## Using it

Check it out at `siblings/library` beside weivel's `core` and `standard` at `siblings/core` and `siblings/standard`,
libffi at `siblings/libffi`, naula at `siblings/naula` and download at `siblings/download`, each at the commit your `repo.json` pins, as CI's dependency checkout does, and add it as a subdirectory:

```cmake
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/siblings/library ${PROJECT_BINARY_DIR}/siblings/library)
target_link_libraries(your_library PRIVATE spisor_library)
```

The library reads weivel and naula from the TOP-LEVEL project's `siblings/`, so the consumer's pins are the ones built, and
it stops with an error naming the missing checkout otherwise. Both targets are built position independent, so they
link into a shared library on Linux. Tests are built only when this repository is the top-level project.

## Reading a JSON file

A library reads every JSON file it keeps (a registry file, say) through naula's
`naula_json_parse_keeping_last_value` instead of calling cJSON directly, and is told whether memory or the text failed
(`NAULA_OUT_OF_MEMORY` or `NAULA_MALFORMED`). It reads a document as `JSON.parse` does:

- **Invalid UTF-8 is refused**, because cJSON accepts it. A library reading a file the way Node
  does decodes it with `spisor_decode_utf8_lossy` first, so the replacement happens where Node's
  does and the parse never sees invalid bytes.
- **The grammar is `JSON.parse`'s, checked before cJSON reads the text**, because cJSON is laxer:
  it skips a UTF-8 BOM, takes any byte up to 0x20 as whitespace, accepts raw control characters in
  a string, and reads `01` and `1.`. So a document starting with a BOM is refused, as `JSON.parse`
  refuses it; whitespace is SP, TAB, LF and CR only; only whitespace may follow the value.
- **A string holding a NUL, key or value at any depth, is refused**, because cJSON would silently
  cut it short at the NUL.
- **An unpaired surrogate escape such as `\ud800` reads as U+FFFD**, which is what Node's UTF-8
  encoding of such a string holds; `JSON.stringify` emits one for an unpaired UTF-16 value, which a
  Windows environment variable or argument can carry. cJSON refuses it, so naula rewrites the escape
  before cJSON reads the text.
- **A duplicated key keeps its first position and its last value**, so every cJSON lookup and
  iteration over the tree sees what JavaScript sees.
- **Environment names are case-sensitive, except on Windows**, where they match ordinally ignoring
  case, as Windows compares them: every check, read and block C makes of an environment matches names
  through `spisor_environment_names_match`, so `Path` beside `PATH` is one variable given twice there
  and refused, and two variables elsewhere.

## The one command

`install/install.sh` (macOS and Linux) and `install/install.ps1` (Windows) are what the one command
runs. Each reads the catalog it is given, fetches the latest `spisor-host` build for this platform
(the `spisor-host` executable, `spisor-boot`, and on Windows `runtime-launcher.exe`) into
`<cache>/bundles/spisor-host/<version>/`, every file checked against its size and SHA-256, and runs
that `spisor-host install --catalog=<catalog>` with the rest of its arguments, which installs
everything else. A file already there with its hash is not fetched again. **A version number never stands for two
contents**: a version that was installed whole and that the catalog lists with other files is refused before anything is
stored, by the scripts for `spisor-host` and by `spisor-host install` for every item of the catalog; one whose bytes on
disk changed is repaired. So every change of an item's files needs a new version number, and a build that did not change is
listed with the files it had. They need only what each
OS ships: curl, `sha256sum` or `shasum`, and awk on macOS and Linux (a Linux without curl is told to
install it), PowerShell on Windows.

**One record names what is in use**: `<cache>/hosts/spisor-host.json` holds every host, library, language host, loader
and plugin by version and content (`runtime/src/active_set.h`), and everything that starts takes its versions from
there, never the newest on disk. An install works in three parts:

1. It stores every item beside the installed ones, each version in its own folder. Nothing that runs reads any of it.
2. It takes the registry lock, which a start takes to record its run, looks once more that nothing runs, checks that
   every item is there and whole, puts `spisor-boot` in place, and replaces that one record. A part that could not be
   stored, a window that opened meanwhile, or a `spisor-boot` that cannot be written means no switch: the installed set
   stays as it was, and the report names the part.
3. It does what is left: the catalog put first in `catalog.sources`, since an earlier source wins an item and the next
   update would else go back to an older one; the plugins enabled; the hosts registered with their commands and entries.
   The record keeps what is left as `unfinished` until it is done, so whatever starts next finishes an install that was
   stopped, without the network (`runtime/src/install_finish.h`). The commands and entries of the version before stand
   until theirs are replaced, and `spisor-host update` tries again what was refused.

Who does which part of `unfinished` (`runtime/src/unfinished.h`), so that nobody starts a program for somebody else:

| who | does |
|---|---|
| a command of `spisor-host` | everything; for each native host left it starts that host's `register` |
| a native host's own program | its own registration and entry, no other host's |
| a layer that starts | the shared parts: sources, plugins switched on, Node, `spisor-host`'s own record; it registers no native host |

Several may finish at the same moment, and an update may come in between. The shared parts are done under the registry
lock, which an install takes to switch, from what the set in use keeps then, and are taken out in the same hold. So
whoever was held brings back neither an older Node nor an older order of the catalogs, and a plugin added meanwhile
keeps nothing undone. A native host's row goes out once its entry stands, by the `settle` that wrote it, and not
before. What was done for a loader of the older form at another version than the one now in use is put back to be done
again. The names the user agreed to give up stay in the record until the last host is registered. A layer compares its
host's registered version with the one in use whatever finishing came to, and is refused with "the last update is not
finished" when they differ. `spisor-host`'s own references name no native host, which records its own.

**`<cache>/boot/spisor-boot` is replaced by the one of the `spisor-host` about to be used**, when its bytes differ
(`runtime/src/boot_place.c`), and before the record: a new one reads the record of before, while an old one may not
read the new. So an install stopped between the two leaves every command working. On Windows one that runs, which it
does for as long as the window it started, stays on the disk as `spisor-boot.exe.old` and goes on; a sweep deletes it
once it ended. Whoever starts `spisor-boot` meanwhile finds the one or the other, and a command shim tries again for a
second when Windows refuses it. A disk without hard links has an instant with none, and an install ended right there
leaves none: every command of `spisor-host`, every start and every turn of a running layer first moves the newest one
set aside back (`runtime/src/boot_restore.h`). Adding a plugin to a set does not touch it.

So an install stopped at any moment leaves the set before or the new one, never a part of each. The set before stays on
disk until another one takes the place of this one, and installing from its catalog again is the same switch backwards.
A spisor-host before 0.2.0 cannot read the record, so a catalog that lists one is refused, and its own `install.sh`
installs it.

**A record that cannot be read counts for nothing**: one that is broken, empty, or of a shape this version does not know
(`runtime/src/active_set_shape.h`). No part of it is used, a start is refused with the one sentence that mends it, and
the next install writes a new one, keeping the old as `spisor-host.json.unreadable`. A file another program holds alone
is tried for a second first, as every file the library opens on Windows is.

The processes of one state share its records, and no version reads what an older one wrote, so an install that would
replace a host or a library is refused while anything of the state runs, naming the application whose windows are to be
closed and the processes with the program each runs, since a window that hangs shows nothing to close and an id is given
on (`runtime/src/install_gate.h`); it sees them by their run records, which count for as long as their process lives, also after the machine slept. One that
replaces none, as for another plugin, installs beside open windows. Without a record that can be read nothing says what
a window runs, so any open one is in the way. A window of a spisor-host before 0.2.0 records its run only once it is up,
so one opened in the last half second before the switch is not seen: both scripts say at the start that every window is
to be closed and none opened until they have ended. A start that began before a switch and records its
run after it is refused, to be started again.

**A library and a program loading it have to be of one library form** (`runtime/src/library_form.h`), the number that
says how a library offers itself: 1 is a library carrying the text of its contracts. `library.json` and the `host.json`
of a language host, of an interface and of a native host state it as `libraryForm`, and a catalog lists it at each
version. Right before a set would come into use, by an install or because a plugin brings the first host of its
language, each host it would start is compared with the libraries it boots: one stating none, or another number, keeps
the whole set out of use, and what is installed runs on unchanged, its spisor-boot too. What the catalog lists and
nobody uses is not compared, and a version it lists no more is read from its manifest on the disk. The versions fetched
by then stay beside the installed ones, so that the next install fetches none of them again, until a newer one is there
and the sweep takes them. `catalog build` leaves out every version of another form than its own and names it on stderr.

**Whoever pinned a language host before this number existed takes the pin out** (`plugins.<language>-host.pin`), then
runs `spisor-host update` again. A spisor-host before 0.7.0 keeps the pinned one beside the new libraries, which it
cannot load, so no plugin in that language starts until then.

A plugin moves by itself, by `updates.check` and the next start, only while the catalog lists every host and library of
the set at the version it holds. Once it lists a newer one, its plugins are written for that, so the check fetches
nothing, says so, and `spisor-host update` switches the whole set: it installs from the recorded sources as `install`
does, then runs `updates.run`. A recorded folder that cannot be used any more still counts by what it listed last, or the
update would go back to the release recorded before it: `update` says so as a note when the folder is gone, which one on a
drive letter that is not there is too, and exits 1 when its index is cut or unreadable. A folder on `\\host\share` is not
supported: its index is refused, since its files leave the source, and `fetch` takes no `file:` url with a host. While a
recorded source never listed anything here, nothing is switched, and the refusal names the settings file and what to take
out of its `catalog.sources`: nothing drops a recorded source by itself. An `install --catalog` that names a folder
without a usable index writes nothing and exits 1.
A plugin the settings pin (`plugins.<id>.pin`) runs at that version while it is
installed, whichever spisor-host installed it, and an install takes it into the set; a pin that is neither listed nor
installed means no switch, and the report names the pin.

**A fix names a program the user can run.** `spisor-host` is not on the PATH, so a fix is written as `spisor-host
update` in the code and printed with the path of the one that prints it (`runtime/src/host_advice.h`); spisor-boot,
which is that of no version, names the one in use, else the newest installed, and the release's install script where
none is. An application's own entry gets the sentence as `{{json:mendFix}}`. On Windows a path that needs quotes is written as
PowerShell calls it.

No catalog is published yet, so a run without one is refused. Pass a local one built by
`spisor-host catalog build`:

```
sh install/install.sh <path to catalog.json> [install options]
powershell -ExecutionPolicy Bypass -File install/install.ps1 <path to catalog.json> [install options]
```

A language's host item, an interface item and a native host are staged by `stage-bundle`, which names no language and no
item:

```
stage-bundle language-host <directory> <version> <language> <runtime> <entry> <host-data json> <weivel_core> <weivel_standard> [<file or directory>...]
stage-bundle interface <directory> <version> <interface id> <binary> <weivel_core> <weivel_standard>
stage-bundle native-host <directory> <host.json> <program> <weivel_core> <weivel_standard> [<file or directory>...]
```

`language-host` writes `host.json` as `{"kind": "language-host", "id": "<language>-host", "version", "libraryForm",
"language", "runtime", "entry"}` followed by every member of the host-data file, and copies the entry, each further file
or directory and the build's `weivel_core` and `weivel_standard` into the bundle. The host-data file is trusted build
input, written by the build that stages the item: it must be a JSON object naming each member once, and neither
`application` nor any of those seven. The entry and the files are relative paths read from the working directory and
keep that path in the bundle, under `<platform>/` for a `native` runtime, whose entry `host.json` then names as
`<platform>/<entry>`. Every source must be a real file or folder: a link, or on Windows any reparse point, is refused
wherever it stands, at the top of an argument or inside a folder. `interface` writes `{"kind": "interface", "id",
"version", "libraryForm", "runtime": "native", "entry": "<platform>/<binary's name>"}` with the binary and both
libraries under `<platform>/`; the binary's name must be one a catalog can list and neither library's. `native-host` is
told of below. Every mode checks its arguments before writing anything. `<directory>` loses its trailing separators and
must name a folder of its own, never a root, a drive, `.` or `..`. The item is staged in the sibling
`<directory>.staging` and, once every file is in it, swapped in: the bundle before moves aside to the sibling
`<directory>.previous`, the staging folder is renamed into place, and the previous folder is removed, or renamed back
when the staging folder could not be. A staging or previous folder left by an earlier run is removed first.
`<directory>`, the staging folder and the previous folder are replaced only when each is missing, empty, or a real
folder holding a top-level `host.json`; anything else, a link, a file or a folder that is no bundle, is refused by name
and left as it is. So a refusal at any step leaves the bundle staged before as it was. `stage-bundle platform` prints
the platform key a bundle staged here is for. `spisor-host catalog build --host <bundle>@<platform>` lists each under
the kind its `host.json` names.

**A native host is a program of its own that an install stores and starts**, such as a loader written in C. Its author
writes one `host.json` (`runtime/src/native_host.h`), here that of an invented one:

```json
{
  "id": "quill-loader",
  "version": "2.0.0",
  "label": "Quill",
  "commands": ["quill"],
  "frontDoor": "quill-proxy",
  "requires": ["quill-notes"],
  "libraries": ["runtime", "quill-library"],
  "pages": "quill-pages",
  "closing": "close every Quill window",
  "servesInside": false
}
```

`label` is what the user knows it by. `frontDoor` is the one plugin that holds the front door and `requires` lists the
others the host cannot run without. `libraries` are stored with it, and `pages` is the library that draws, without which
it runs too. All but the first three may be left out, and a member that is none of these is refused by its name.
`stage-bundle native-host` adds `kind`, `libraryForm`, `runtime` and `entry`, which the author may not name, and puts
the program under `<platform>/` as `<id>`, beside both libraries and the files. A catalog lists it as a `host` of that
platform, called by its label.

An install takes a native host only when the user chose it, or when it is in use already
(`runtime/src/install_native_hosts.h`). On a terminal `spisor-host install` asks for each of the others by its label,
and `--host <id>`, as often as wanted, answers beforehand. Without a terminal they are left out, each named on standard
error with that flag, and the install still exits 0. `update` names none. A `--host` that names no native host of the
catalog is a misuse, refused with those there are before anything is installed. With the host come its plugins, its
libraries and its pages, and the record says for it where each of the libraries lies. The setting `interface` names the
library that draws in place of the one in `pages`, and with `none` there is no such library. A catalog does not say
which of its libraries draw, so any of them is taken at its word, and one it lists no more leaves the host its own
`pages`. A plugin or a library that no catalog lists, or a `host.json` that is wrong, leaves the set in use as it is,
and a first install goes without that host.

**A native host registers itself**, since only its own program knows the application. An install, or a command that
finishes one, starts it (`runtime/src/install_register_native.h`) as

```
<program> register --result <file> --portable <folder> --state <folder> --cache <folder>
```

The three folders are those the install works in. The program goes by them alone: without one it writes a refusal and
ends, and it never looks into its environment or for the places of the machine instead, since those may be another
installation. It calls `hosts.register_host` with them and no commands, then `changes.settle` for its entry with the
same `cache` and its own `version`, writes `{home, commands, refusedCommands, entry}` to the file and ends with 0.
Where the application is not there it writes `{missing: {message, fix}}`, which counts as done until the next install;
what it refuses it writes as `{refused: {message, fix}}` and ends with something else. `said: [{message}]` beside either
of the first two is what it told the user meanwhile. The report's row of the host tells all of that in its `entry`: why
there is none, each file that was left as the user changed it, and what was said. An install, an update and any command
that finishes one write it on standard error too. One that crashes, writes
nothing or takes longer than two minutes is named by its label, the set in use stays, and the next command starts it
again.

`register_host` takes what the program need not know from the `host.json` of the version in use: the label, `closing`,
the words an install shows while its windows are open, `frontDoor`, `requires` and `servesInside`, whether the host
runs inside its application. It asks for the commands, each of which starts the program with `open`, references and
enables the plugins, and takes over the names the user agreed to give up. A program an update overtook is refused with
"start it again": the version is compared under the registry lock at every write, of the references, the registration,
each command and the entry, so an older program writes nothing over what a newer one wrote. Folders that hold no such
host are refused too, and so is a call without folders, of `register_host` or `settle`, from a program that lies in
the bundle of the native host it is for.

**The frame of a native host**, `program/`, does all of this for a program written in C, linked into it as the CMake
target `spisor_program` beside `spisor_allocator`; everything else it needs comes with the target. A project that adds this one turns the target on with
`set(SPISOR_PROGRAM ON)` before its `add_subdirectory`, and pins `weivel/c` beside `weivel/core` and `weivel/standard`;
nothing of a test comes with it. `spisor/loader-stub` is such a project. `program/test/quill_loader.c` is one here, and
includes nothing but the headers in `program/` named here and the public ones of `cli/` and `runtime`.

- `spisor_program_open` finds the program's id, version and cache from where its file lies, and refuses one that lies
  anywhere but in the cache its environment names. **It is recorded as running before it reads what is in use**, and its
  libraries before the first of them is loaded, so no sweep takes a file it runs from and no install replaces one while it
  is open. That record is stamped again soon after a sleep of the machine or a change of its clock, or it would look like
  that of a program gone. One an update overtook in between is told to start again. A library cut short is refused before it is loaded.
- Started with `register` it goes by the folders it was handed, and what refuses it is written to the result too.
  `spisor_program_environment` names them as well, and `spisor_program_state` and `spisor_program_cache` answer the two
  a program needs, so it never asks `places` where things lie.
- `spisor_program_register` calls `register_host` and `settle` with those folders and its version, and answers the
  install. `spisor_program_finish_registration` is for every other start: it does the same when this version is not
  registered or its entry is still to be written, says which command names another program holds and which files it left as
  the user had changed them, and goes on with a word about it, at every start, when that is refused again but this version
  is registered. `register_host` notes in the set in use that the entry is still to be written, and
  only `settle` takes that out, so a start with nothing to do reads two files and takes no lock. The entry itself is not
  compared at a start: one that changes without a new version cannot be released, since the check `released-numbers`
  refuses a program that changed and kept its number, and a new version registers anew.
- **An install whose entry is refused says what became of the registration.** The fix names the file to repair. A first
  registration asks `changes.look` before it writes anything, so while a file is broken no command registers the program
  only to take it back. One refused later all the same is taken back: its commands and the
  settings of its plugins go, and a name taken over is given back.
  It is left where an earlier version was registered, whose command would go with it, and where the program also runs
  elsewhere, and where undoing it fails, which the refusal says. The program stays installed either way, so whatever
  starts next tries again.
- `program/environment.h` reads an environment as the system does, in UTF-8 on Windows too, where `getenv` answers in
  the code page. `spisor_program_find_home` takes the application's home from a list of places: variables in their order,
  then folders in the user's own, of which the first that is there counts. A relative path is refused by the name of its
  variable, and the install shows that refusal and its fix as its own reason. A list is data of the loader, so its test
  hands `spisor_program_home` the same list and any environment.
- `spisor_program_refuse` answers an install with what else a program refuses. One that ends without an answer is told as a
  program that broke, with the advice to update or report it.
- `program/cache_files.h` names what an entry may run or read: the starter, the file of the set in use, and the sentence that
  says how to mend an install.
- With the proof kit on, `spisor_program_test_hooks` is the frame for a loader's tests: linked in place of
  `spisor_program`, it ends the program at the step `SPISOR_TEST_STOP` names, `recorded`, `read`, `registered` or
  `settled`. It is a test-only target, so `spisor_refuse_test_only_links` refuses a release that reaches it.
- `spisor_program_service` finds a table in the libraries of its `host.json`, `spisor_program_pages` in the one that draws,
  which is loaded only then.
- `spisor_program_show_pages`, in `program/pages.h`, shows the program's pages in its terminal: it sees whether anybody would
  see them, opens the terminal, runs it and closes the pages and the terminal in that order. What they are, the program
  says with three calls. `program/page_table.h` passes each page on to who makes it by what its name begins with, so
  the pages of `pages.0` stand beside the program's own, and `program/service_refusal.h` tells the user why a service
  declined. The proof kit has `stand_in_terminal`, which draws nothing and presses the keys a test wrote down.
- `spisor_program_action` runs an action of one of its plugins in the terminal. `spisor-host action` is the same code,
  `program/action.c`.
- `spisor_program_say` writes a message and what to do about it, with nothing in them that could command a terminal, from
  any thread. The two are one entry: one that equals the last is only counted, and `spisor_program_say_again` writes
  each once more, with its count beside it, once an application has drawn over them. What comes back after that is
  written anew. `spisor_program_say_passing` writes one that is over once it was read, which is never written again.
- `program/layers.h` opens the layers of a session through `layers.0` for a loader and its command, tells how each plugin
  stands, has them last as long as the application, and gives them back; it also reads the note of a launch around this
  one and adds the program's own. `program/portable.h` answers the folder of the user's settings and accounts.
- `spisor_program_version` answers the version that runs, which `layers.0` is asked with.

The `typescript-host` item every TypeScript plugin runs on, a `language-host` of `typescript` started on `javascript`,
is weivel/typescript's program bundle, staged by the build target `typescript_host_bundle` into
`bundles/typescript-host` beside `spisor-host`'s bundles. The target runs `host/bundle/typescript_host_bundle.cmake`,
which runs `node <checkout>/dist/bundle/bin.js program` on the `node` on the `PATH`, so it is not built by default and
needs `siblings/typescript` (or `SPISOR_WEIVEL_TYPESCRIPT_DIR`) installed and built with `npm ci` and `npm run build`.
It copies koffi's package with this platform's prebuilt only and the wire's addon `native/weivel_addon.node` the
checkout's build left, where the bundled program looks for it beside itself to carry a plan's exports and imports,
refusing a checkout whose build left none, writes the host data, and calls `stage-bundle language-host` with
`weivel-host.mjs` as the entry and `weivel-host-in-process.mjs`, `node_modules/koffi` and `weivel_addon.node` as its
files. The host data carries `inProcessEntry` and the Node every JavaScript host runs on, `node {pinned, minimum,
builds}`: the pin and each platform's archive with its SHA-256 come from `host/bundle/node.json`, copied from
nodejs.org's `SHASUMS256.txt` and never computed from a download, and the minimum, the lowest Node a `PATH` may offer
instead, is weivel/typescript's `engines.node`. The script refuses a pin older than that minimum, a build that is not
an https archive with a SHA-256, and a pin with no build for this platform, and install refuses a pinned archive
whose url is not https as well. Moving Node is a change to `node.json` and
a new `typescript-host`, never to `runtime`; every installed item started on `javascript` that pins Node must pin the
same one.

The `c-host` item every C plugin runs on, a `language-host` of `c` started on `native`, is weivel/c's host program,
`weivel-host`, staged by the same build target as `spisor-host`'s bundles into `bundles/c-host` beside them. The target
runs `host/bundle/c_host_bundle.cmake`, which calls `stage-bundle language-host` with `weivel-host` as the entry, the two
shared libraries it links, `weivel_c` and `weivel_c_standard`, as its files, and empty host data: a C plugin links
`weivel_c` too and shares the program's copy, and nothing but the program runs it, so the item carries no runtime of
its own and no `inProcessEntry`. On macOS and Linux the program and its standard module find their libraries beside
themselves, never at a path of the building machine. A layer of `c` runs `weivel-host <runtime binary> c <loader id>`,
the program taking `runtime` as the provider library its `library.json` declares; a plugin's entry is its shared
library exporting `weivel_c_plugin_entry`, and an action calls a method of a service the plugin registered with
`weivel_c_context_register_methods`.

`spisor-host marketplace build --list <path> --out <path> [--token-env <variable> --token-host <host>]` builds the generated copy of a marketplace
list with `marketplace.build`, stamping it with the current UTC time, and writes it to `--out` atomically, creating the folder
it lies in. `--out` may not be the list itself. A list and its copy are format 2. Each entry is resolved through naula from
its `at` places along the repo's own history to its true tip, and the copy carries the places beside the name that
tip states and the owner/name of the first home, in naula's order, serving it. Every entry is marked `firstContact`:
a build keeps no record of any entry's places. A copy already at `--out` is the
previous copy: an entry naula answers nothing current for is carried over from it unchanged, or, when it has none, printed as skipped with its reason, and
the copy is still written. `--token-env` names an environment variable holding an access token, which naula's providers send
only to the host the places name (never to another host, a redirect included) and which is never printed or written.
`--token-host` is required with `--token-env` and names the one host the token is for, `github.com` for places on GitHub or
the instance host; a variable that is unset, empty or not usable as a token is refused, and so is a list holding a place on
another host, before anything is resolved. A list with entries whose copy would hold none (every home refused, rate limited,
not found or lost to the network) is refused with the reasons seen and writes nothing; an empty list still writes an empty
copy. Gitea, Forgejo and Codeberg answer 401 to a lookup by number without a token. A refusal writes nothing, leaves an existing
copy as it was and exits 1; a name in a message is printed with its control characters escaped, and the JSON the commands
print has 0x7F and U+0080 to U+009F escaped as well.

What a loader's commands run is `spisor-host open <loader> [words]`. Without a word, in a terminal, it shows the interface
over that loader; when the interface ends with the exit code 90 (`RUNTIME_INTERFACE_START_EXIT`), which is how it says
that the user chose to start the application, the application runs in the same terminal and its exit code is the
command's. An interface that was killed left the terminal as it drew on it, so `open` puts that back as it was
(`cli/terminal_state.h`). With words, `open` is `launch`: the application gets them unchanged, with everything the loader gives it. Two
words are read here first: `--` hands everything after it to the application, and a word of the loader's
`pathCommands.words` belongs to the loader, followed by nothing, by `providers`, `accounts`, `models` or `settings` to
open the interface there, or by `action <plugin> <action> ...`. Without a terminal, in a script, in a pipe or in CI, a
bare command is the application's too, since nobody could leave an interface there, and the loader's word is refused. An
install whose `interface` setting is `none`, or whose catalog lists none, starts the application.

A command name another program holds is left out of an install and named in its report (`refusedCommands`) and on
standard error, with the file that starts it. On a terminal `spisor-host install` asks for each such name whether to take
it over, naming every file it would rename, and only a yes does; `--take-command <name>` says so without a terminal. A
folder the PATH names twice, however each is written or linked, counts once (`runtime/src/same_place.h`), and one the
user's own Path names with a variable is known by what that stands for. A name given there that no loader or native host
of the catalog asks for is a misuse, refused with the commands there are before anything is installed. It
asks only where its standard output is a terminal, since a program run without a window has a console nobody sees, and
what was typed before the question answers nothing.

`spisor-host install --catalog <path or url>` prints its report on standard output and exits 1 when something stayed
undone, each on standard error with its fix: a plugin or host it could not install, and an application that is not
installed and was not found, that nothing here can install, or whose install failed, and a command name the user wanted
taken that something else still holds. An application left out with
`--application <id>=skip`, or by choosing skip on the terminal, counts as done.

`spisor-host install --name <[marketplace/]name> --application <id> [--accept <id>] [--accept-rewrite <commit>]
[--accept-number <account>=<number>,...] [--accept-at <place>,...]` installs one
plugin by the name a marketplace gives it, from the marketplaces listed under `marketplaces` in the portable `settings.json`,
into the `plugin` folder (from `paths.resolve`) of the home of the registered application `--application` names; without
`--application` it is refused. No host runs a plugin deployed this way yet, since hosts move to deployed plugins in plan four.
It reads each source's copy with `marketplace.read` into a fresh folder under the cache that it removes again, and a source
that cannot be read is printed with its fix and skipped while the others are still searched; a source that names a `provider`
is printed as skipped, since only a plugin can ask it. `marketplace.lookup` settles the name: a name found under two ids lists
each `<marketplace>/<name>` form and installs nothing, and one found nowhere says so. `marketplace.remember` checks the id
and its places against the ones on record for that marketplace and name, and, for a bare name, for the bare name too, so a
name that moves to another marketplace asks as a changed id does; a different id prints both ids and installs nothing until
the command is run again with `--accept` naming the new id, and the same id at other places prints both lists and installs
nothing until `--accept-at` names the offered places, so a copy that keeps an id and points it at a copy of the repo never
installs unasked. The record, `<state>/marketplace-names.json`, is format 2; a record of format 1 is refused, with the fix to
remove it. `install.by_id` then resolves the id from the remembered places through naula to the repo's true tip, where
every home is equal, reads the index of the latest release of every home serving that tip, by number, takes the
highest `latest` they state (a lagging mirror lacking it takes no part, and when two or more of them publish an index
and one alone offers the version, a note names the version and that home), requires every home offering that version
to state one whole commit and the same files (else `releases-disagree`), requires every home serving the tip, the
offering one included, to say the tip holds that commit (a home that says no is named in the refusal; only another home
witnesses it, so with no other such home the install goes ahead and prints a note that only the publishing home vouched
for it; a binding is about the commit, not the bytes, so a release only one home publishes for a commit is that home's
build), installs
it into the cache and deploys it under the name the true tip states, and only once that has succeeded are the names
recorded, so a failed first install records nothing. A history rewritten since naula kept its true tip (no
admitted home that answered holds that tip any more, and every one of them serves one other line) prints both tips and installs nothing until
`--accept-rewrite` names the offered one; accounts whose numbers the repo's
records disagree on, which a deleted and re-registered account also causes, print each account and both numbers and install
nothing until `--accept-number` lists each one as `<account>=<number>`; a refusal that is neither is printed as a refusal,
and the four flags are never taken for each other. A cache naula could not keep the true tip in is printed as a
warning, and an install whose places the cache showed no record of before prints a note that naula kept none. The JSON of
what was installed, naula's verdict on every home among it, is printed, then what `install.warnings` finds the plugin
depends on by a name. Everything printed that came from a source, a copy or a refusal is printed with its control characters
escaped; the command takes no `--catalog` or `--plugin`.

## The command line library

`cli/` holds what a program written in C needs for its command line, linked into it as the CMake target `spisor_cli`:
words and options, answers and refusals, questions and secrets, the terminal it runs in, and the programs it starts. `spisor-host`,
`spisor-boot` and `stage-bundle` are linked with it. It needs `spisor_library` and nothing of `runtime`, and it names no
host: a program says once who it is, with `cli_speak_for` (`cli/output.h`). `cli/test/orchard.c`, a program of an invented
name, is linked from its every object without `runtime`, so what needs more does not build.

- **Words** (`cli/words.h`): a table of words with a line of help each, and words below a word. `--help` in place of a word
  or right after one says what there is. A word that is not there is refused without repeating it or what follows, since
  either may be a secret.
- **Options** (`cli/options.h`): `--name value` or `--name=value`. What stands after `--` is no option, `--json` included, so a
  program can hand it on. An argument too many is refused without repeating it.
- **Answers** (`cli/answer.h`): a table for a person, no wider than the terminal and with no colour where `NO_COLOR`, a dumb
  terminal or no terminal asks for none; JSON where standard output is no terminal or `--json` is given. A text
  that is cut ends in "...", the column named as the vital one is never cut, and where the columns find no room side by side
  each row is written whole, one line for each column. `spisor-host status` answers this way.
- **Exit codes** (`cli/output.h`): 0 done, 1 refused, 2 misused.
- **Quiet runs** (`cli/quiet_run.h`): a program is asked something while this one goes on. It has no window, its standard
  input is at its end, and its output, up to what the caller allows, and the end of its standard error are answered with
  the exit code; what was cut is said. The timeout, a stop from another thread and the end of this process end it with
  every program it started, except one that left its process group or its job. What it leaves behind when it ends by
  itself goes on, so asking a program that starts a service leaves the service running. One that may be let go writes to
  files in the temporary folder, which is named when it takes none, and is ended once it wrote 64 MiB more than is kept;
  once let go, nothing limits it. On Windows the program behind the
  batch file npm wrote is started itself (`cli/npm_shim.h`).
- **A child in the terminal** (`cli/child.h`): one that stops itself with Ctrl+Z has this program and the rest of its
  group stop too, so the shell has its prompt, and `fg` has all of them go on; one that stops its whole group is not
  stopped a second time. When a signal ended it, or on Windows it ended with any code but 0, and it left the terminal
  set otherwise, the settings from before are put back, the second screen, the mouse, the focus, marked pastes and the key
  protocols are ended and the cursor is shown. After any other end nothing is written, nor in a terminal
  of another session. Windows does not say that a program was killed: who ends one chooses its code.
  `cli/run_command.h` runs a command the user has that way, and starts the program behind the batch file npm wrote itself.
- **Stops** (`cli/stops.h`): Ctrl+C, a closed terminal and a request to end are taken as a question a program asks when it
  is ready to end, so it can put away what it opened first.

On quiet runs stands the asker of a page (`program/asker.h`), which needs `runtime`'s threads: a command of an application
is asked while the page stands, its answer comes with its time, the one before is kept as what it is, and a page that is
left ends the question, but never a change nor a command that may be starting what others use, which goes on by itself. What the command said is read by `program/command_answer.h`: its JSON, or why
there is none.

Below both is one silent run, `src/quiet_process.h`, which `runtime` uses for `tar`, a runtime's `--version`, an action's
layer and a native host's `register`.

Its headers are included as
`cli/<name>.h` and are offered to no other repository yet. What stands on `runtime` as well is the frame of a native host,
`program/`.

## Path vectors

`test/vectors/path-join.json` is generated by `node scripts/path-vectors.mjs`, which runs Node's own
`path.win32` and `path.posix` over the case list, and it is committed so the C tests need no Node.
The tests check every vector under BOTH platform rules on whichever OS runs them. The vectors were
generated with Node v26.3.1, whose Windows join also handles reserved device names (`CON`, `COM1`
and the rest); regenerate them and re-run the tests when moving to another Node.

## cJSON and JSON reading come from naula, the transport from download

cJSON is naula's `naula_cjson` target, which `spisor_library` links publicly; naula vendors it unmodified, and it is
the only cJSON a binary carries. Every JSON document is read through naula's `naula_json_parse_keeping_last_value`
and UTF-8 is checked with `naula_json_is_valid_utf8`, so a binary that links `spisor_library` also links naula.
`runtime` reaches hosts through `intisy/download`, pinned in `repo.json` at `siblings/download` like naula: `fetch.get`
takes an https body with `download_fetch_into_file`, whose partial file and pinned hash are download's, into a
staging file of the call's own beside the destination, and moves it into place only once the answer's texts are
taken, so running out of memory writes nothing; it hashes through download's SHA-256. A server that fails for a moment
is asked again (`runtime/src/fetch_repeat.h` says when, how often and how long), and `spisor-host install` and `update`
say so on standard error while they wait. An install, an update and an update check that used up the tries of a server
with one file ask it once for each further one until it answers again, and a layer that ends stops the check beside it, its download and its
pauses included. A name that does not resolve is not asked for again, for that is a computer
without a network. `fetch.get` keeps only what is its own:
the `file:` urls of `fetch.get`, copied into the same staging file under the same hash check, and hashing a whole
file. download keeps its own
allocator, so an out-of-memory test fails none of its allocations. naula's allocations go through this repository's
allocator: both `spisor_allocator` and `spisor_allocator_counting` also answer naula's (`src/naula_allocator.c`), so an
out-of-memory test counts and fails them as well. Each binary installs cJSON's hooks once, with
`spisor_json_use_library_allocator`, never with naula's own, since both would point the one cJSON at the same allocator. A binary whose fetch
objects carry the test hooks links `naula_test_hooks`, which links `download_test_hooks`, which alone allows plain http
to the loopback fixture; every other binary links `naula`, and with it `download`.

## License

[![MIT License](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
