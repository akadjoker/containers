# ct::containers

Header-only C++14 containers and utilities, built as a faster, leaner
replacement for the relevant parts of the standard library. No exceptions,
no hidden allocations, no speculative API surface - every type here exists
because something needed it.

## Usage

```cmake
add_subdirectory(containers)
target_link_libraries(your_target PRIVATE ct::ct)
```

`ct` (alias `ct::ct`) is a CMake `INTERFACE` target that just adds `include/`
to your include path. There's nothing to build or link - include what you
need. The only exception is threading: [thread.hpp](include/ct/thread.hpp) and
[threadpool.hpp](include/ct/threadpool.hpp) need pthreads on POSIX, so link
`ct::threads` instead of `ct::ct` in targets that use them. Network users link
`ct::sockets`, which adds `ct::threads` and Winsock (`ws2_32`) on Windows.

When `containers` is added as a subdirectory, the test suite and the
benchmarks are off by default, so consumers do not fetch GoogleTest or build
`-march=native` binaries. Turn them on with `-DCT_BUILD_TESTS=ON` and
`-DCT_BUILD_BENCH=ON`; both default to on when this is the top-level project.

`-DCT_BUILD_COMPARE=ON` (off by default, also when top-level) adds `bench/compare`: programs that measure `ct`
against `std` and other libraries (abseil, boost, ankerl, fmt). They include those libraries on purpose, so that
folder is the one declared exception to the no-std rule. `tools/bench_compare.sh` builds and runs them; the method,
numbers and conclusions are in [docs/COMPARACAO.md](docs/COMPARACAO.md).

```cpp
#include <ct/vector.hpp>
#include <ct/string.hpp>

ct::Vector<int> v;
v.push_back(42);
```

Requirements: a C++14 compiler. No external dependencies for the library
itself (GoogleTest is fetched only to build the test suite).

## Design rules

- **Header-only.** Every container is a single `#pragma once` header under
  `include/ct/`.
- **Fail-fast, not exceptions.** Invalid usage (capacity overflow, bad
  handles, etc.) calls `abort()` instead of throwing. See
  [tests/test_limits.cpp](tests/test_limits.cpp) for the exact guarantees.
- **No comments in the source.** The API is meant to read like the standard
  library's own headers: consistent naming, small surface, no prose.
- **No smart-pointer-by-default design.** Ownership is explicit; `ct::Rc`,
  `ct::Unique`, `ct::Weak` in [ptr.hpp](include/ct/ptr.hpp) exist for the
  cases that actually need shared/weak ownership, not as a default.

## What's in here

| Header | Type(s) | What it is |
|---|---|---|
| [vector.hpp](include/ct/vector.hpp) | `Vector` | Dynamic array, `std::vector` replacement. `resize_for_overwrite(n)` and `append_uninitialized(n)` grow without filling trivial elements |
| [deque.hpp](include/ct/deque.hpp) | `Deque` | Power-of-two ring-buffer double-ended queue |
| [stack.hpp](include/ct/stack.hpp) | `Stack` | LIFO adaptor over `Vector` |
| [queue.hpp](include/ct/queue.hpp) | `Queue` | FIFO adaptor over `Deque` |
| [priority_queue.hpp](include/ct/priority_queue.hpp) | `PriorityQueue` | Binary heap adaptor over `Vector` |
| [string.hpp](include/ct/string.hpp) | `String` | Small-string-optimized string, `std::string` replacement |
| [span.hpp](include/ct/span.hpp) | `Span`, `StringView` | Non-owning views over contiguous data |
| [array.hpp](include/ct/array.hpp) | `Array` | Fixed-size array, `std::array` replacement |
| [numconv.hpp](include/ct/numconv.hpp) | `write_shortest`, `parse_double`, `parse_float` | Shortest round-trip text of `double`/`float` (Schubfach) and correctly rounded text to number (Eisel-Lemire with an exact slow path, hex and inf/nan included); no locale, no `<charconv>`. `String::number_shortest`, `String::to_double`, `String::to_int(int &)` (checked) build on it; `String::to_int()` saturates at `INT_MIN`/`INT_MAX` |
| [arena.hpp](include/ct/arena.hpp) | `BasicArena` | Bump allocator for fixed-lifetime allocations |
| [pool.hpp](include/ct/pool.hpp) | `Pool` | Fixed-size slot allocator with a free list |
| [slotmap.hpp](include/ct/slotmap.hpp) | `SlotMap` | Stable-index container with generation-checked handles |
| [slotmap32.hpp](include/ct/slotmap32.hpp) | `SlotMap32` | Same as `SlotMap` with a 4-byte handle: 20-bit index (about one million slots), 12-bit generation (a stale handle can alias after 2048 reuses of one slot) |
| [flatmap.hpp](include/ct/flatmap.hpp) | `FlatMap` | Sorted-vector associative container |
| [hashmap.hpp](include/ct/hashmap.hpp) | `HashMap` | Open-addressing hash map. Erasing or inserting while iterating is invalid: use `erase_if(pred)`; with `CT_DEBUG_ITERATORS=1` (explicit, never implied by `NDEBUG`, the whole program must define it the same way; CMake option `CT_DEBUG_ITERATORS`) an iterator used after the table changed aborts. Entries over 128 bytes keep the key in the table and the value in a block of a per-map slab (`CT_HASH_INLINE_MAX` changes the limit): a reference to such a value survives rehash and insertions |
| [hashset.hpp](include/ct/hashset.hpp) | `HashSet` | Open-addressing hash set (same iteration rule and `erase_if`) |
| [treemap.hpp](include/ct/treemap.hpp) | `TreeMap` | Ordered associative container (red-black tree): iterators and pointers to entries stay valid across insert and erase |
| [btreemap.hpp](include/ct/btreemap.hpp), [btreeset.hpp](include/ct/btreeset.hpp) | `BTreeMap`, `BTreeSet` | Ordered map and set on a B+ tree with 512-byte nodes taken from a slab (see "Choosing an ordered container"): about 10 bytes per `int` element, `lower_bound`/`upper_bound`, `erase_range`, `assign_sorted`; insert and erase invalidate every iterator, pointer and reference |
| [function.hpp](include/ct/function.hpp) | `Function` | Type-erased callable, `std::function` replacement |
| [variant.hpp](include/ct/variant.hpp) | `Variant` | Tagged union, `std::variant` replacement (no exceptions) |
| [ptr.hpp](include/ct/ptr.hpp) | `Rc`, `Unique`, `Weak` | Smart pointers for the cases that need them |
| [sort.hpp](include/ct/sort.hpp) | `insertion_sort`, `heap_sort`, `intro_sort`, `radix_sort` | Sorting algorithms |
| [json.hpp](include/ct/json.hpp) | `Json` | Self-contained JSON parser/serializer |
| [soup.hpp](include/ct/soup.hpp) | `Soup`, `Node` | Tolerant HTML parser with CSS selectors (see below) |
| [xml.hpp](include/ct/xml.hpp) | `Xml` | Self-contained XML parser; mixed content keeps its order (`text()` before the first child, `tail()` after each child) |
| [rectpacker.hpp](include/ct/rectpacker.hpp) | `RectPacker` | 2D rectangle bin packing (texture/atlas packing) |
| [regex.hpp](include/ct/regex.hpp) | `Regex`, `Match` | Regular expressions with Python `re` semantics (see below) |
| [jsregex.hpp](include/ct/jsregex.hpp) | `JsRegex`, `JsCaptures` | ECMAScript 2024 regular expressions over UTF-16 or Latin-1 input (see below) |
| [unicode.hpp](include/ct/unicode.hpp) | `ct::unicode::to_upper`, `to_lower`, `normalize`, `is_normalized` | Full Unicode case mapping and normalization (NFC/NFD/NFKC/NFKD) over UTF-16 or Latin-1 (see below) |
| [thread.hpp](include/ct/thread.hpp) | `Thread`, `Mutex`, `LockGuard`, `CondVar`, `Atomic` | Cross-platform threading primitives (pthreads / Win32), no `<thread>` |
| [threadpool.hpp](include/ct/threadpool.hpp) | `ThreadPool` | Fixed worker pool with `submit`, `wait_all` and `parallel_for` |
| [stream.hpp](include/ct/stream.hpp) | `Stream`, `FileStream`, `MemoryStream`, `SubStream`, `File` | Generic byte streams for files, memory and bounded views |
| [binary.hpp](include/ct/binary.hpp) | `BinaryReader`, `BinaryWriter` | Little-endian binary serialization |
| [text.hpp](include/ct/text.hpp) | `TextReader`, `TextWriter` | Buffered text input and output |
| [json_stream.hpp](include/ct/json_stream.hpp) | `parse_json` | Optional JSON adapter for `Stream` |
| [xml_stream.hpp](include/ct/xml_stream.hpp) | `parse_xml` | Optional XML adapter for `Stream` |
| [socket.hpp](include/ct/socket.hpp) | `Address`, `TcpListener`, `TcpStream`, `UdpSocket`, `Poller` | Cross-platform IPv4/IPv6 sockets |
| [tls.hpp](include/ct/tls.hpp) | `TlsConfig`, `TlsLibrary`, `TlsSocket` | TLS client with two backends: the system OpenSSL 3 loaded with `dlopen` (default), or mbedTLS 3.6 (option `CT_TLS_MBEDTLS`, downloaded by CMake, never vendored). [tls_backend.hpp](include/ct/tls_backend.hpp) holds the backend interface and the CA store loader, [tls_mbedtls.hpp](include/ct/tls_mbedtls.hpp) the mbedTLS backend |
| [socket_stream.hpp](include/ct/socket_stream.hpp) | `SocketStream` | Blocking TCP adapter for `Stream` |
| [http.hpp](include/ct/http.hpp) | `HttpRequest`, `HttpResponse`, `HttpParser` | Incremental HTTP/1.0 and HTTP/1.1 protocol layer. `reset()` after `Done` drops the finished message and keeps the bytes that follow it, in the middle of a message it keeps everything received so far, after an `Error` it discards the buffer. Requests are parsed strictly (no `Content-Length` with `Transfer-Encoding`, only a final `chunked`); responses follow RFC 9112 (other transfer codings are read until close, `Transfer-Encoding` wins over `Content-Length`). Decoded request paths keep `%2F` and `%25` encoded and reject control bytes |
| [http_client.hpp](include/ct/http_client.hpp) | `HttpClient` | Blocking HTTP/HTTPS client (`https://` URLs or port 443 use `TlsSocket`; `request_tls` takes the host name and an optional `TlsConfig`). No redirect following |
| [http_server.hpp](include/ct/http_server.hpp) | `HttpServer` | Poll-based HTTP server with routes, static files and answers that come later from another thread |
| [secret.hpp](include/ct/secret.hpp) | `random_bytes`, `random_hex`, `write_secret_file`, `secret_equal` | Random bytes of the system, a file only the user reads, a comparison in constant time |
| [ini.hpp](include/ct/ini.hpp) | `Ini` | INI settings parser/serializer with typed getters and file IO. Values are plain text with no escapes and no inline comments; a value that starts with `"` and ends with the matching `"` is unquoted (`""` is a literal quote, line breaks are allowed inside), anything else is kept verbatim, and `dump()` quotes only what would not survive a round trip |

## Changes that can break callers

- **A const map gives const access to its values, in every `HashMap` layout.** In a `HashMap` whose entries are over 128 bytes
  (`CT_HASH_INLINE_MAX`) the value is stored outside the table, and `.value` reached through a `const Entry &` (a
  `const_iterator`, a `const HashMap &`, `for (auto &e : constmap)`) used to be non-const: `e.value.x = 1`, `it->value.bump()`
  or `V &r = it->value` compiled and wrote into the const map, while the same code with a small value did not. They now fail
  to compile with the usual "read-only object" / "discards qualifiers" errors, like the small-value layout always did. Nothing
  changes in how you read: `it->value`, `entry.value` and `for (auto &e : map)` are spelled as before, `find` and `get` of a
  const map still give `const V *` and `const V &`, and an `iterator` still converts to a `const_iterator`. Code that
  wrote through a const map has to get a non-const map (or the value from the non-const `find`) first.
- **No iterator lets you change a key** (`HashMap`, `BTreeMap`, `FlatMap`, `TreeMap`; `HashSet` and `BTreeSet` always gave
  `const K &`). `it->key = k` and `e.key = k` in a loop over a non-const map no longer compile: the key is `const K`. Such
  a write left the element where the old key hashed or sorted it and corrupted the table; `erase` the old key and `put`
  the new one instead. As with `std::pair<const K, V>`, an `Entry` is copy-constructible but not assignable.
- For a `HashMap` with entries over 128 bytes and a small key the `const_iterator` shows a `HashMap::ConstEntry` (a `const
  K key` and a `const V &value`), not `const HashMap::Entry`. Code that spells the entry type for a const map (`const
  HashMap<K, V>::Entry &e : constmap`) should use `auto &` or `HashMap<K, V>::ConstEntry`. `sizeof` and the layout of every
  map and of `Entry` are unchanged ([tests/test_const_access.cpp](tests/test_const_access.cpp) pins them, and the writes that
  must not compile are in [tests/const_fail.cpp](tests/const_fail.cpp), stage `constfail` of `tools/check.sh`).

## Choosing an ordered container

| | `TreeMap` | `BTreeMap` / `BTreeSet` | `HashMap` |
|---|---|---|---|
| order | by key | by key | none |
| pointers and iterators after insert/erase | stay valid | **all invalid** (debug builds abort on a stale iterator) | invalid (references to big values survive rehash) |
| memory per `int`->`int` element | 41 bytes | about 10 | 18 to 24 |
| lookup, 1e6 `int` keys | slowest | within 1.1x to 1.2x of abseil's `btree_map`, 2.6x to 3.9x faster than `TreeMap` | fastest |
| iterating in order | pointer chase | contiguous, 12x to 40x faster than `TreeMap` | slot order, no key order |

Take `HashMap` when you do not need the order. Take `BTreeMap` when you need the order (iteration, `lower_bound`, ranges) and you
do not hold pointers or iterators across a mutation, or when memory or iteration speed matter; build it from sorted data with
`assign_sorted` for the densest layout. Keep `TreeMap` when entries must keep their address (intrusive links, pointers handed to
other code) or when you erase while iterating.

## Hashing

`HashMap` and `HashSet` hash keys through `ct::Hash<K>`. It is provided for
the integral types, `bool`, `float`, `double` (`-0.0` and `0.0` hash alike),
pointers, enums, `StringView`, `String` and `ct::Handle<T>`; any other type
works if it has a `hash()` member or if you pass your own hasher as the third
template argument. `ct::hash_combine(seed, h)` builds hashes for composite keys.

`Hash<String>` is transparent, so a `String`-keyed map or set is searched with
a `StringView` or a string literal without building a temporary `String`:

```cpp
ct::HashMap<ct::String, int> ids;
ids.find("player");
ids.contains(ct::StringView(text, n));
```

A hasher opts in by declaring `is_transparent`, an `operator()` for the other
key type and a static `equal(const K &, const Q &)`.

## IO

`Stream` is the common byte interface for files, owned or borrowed memory,
and bounded slices of another stream. Binary serialization is always
little-endian. Text readers and writers buffer in 4 KB chunks. JSON and XML
remain independent of IO unless their optional adapter header is included.

```cpp
#include <ct/binary.hpp>

ct::MemoryStream memory;
ct::BinaryWriter writer(memory);
writer.u32(42);
writer.string("player");

memory.seek(0, ct::Seek::Set);
ct::BinaryReader reader(memory);
unsigned id = reader.u32();
ct::String name;
reader.string(name);
```

## Network and HTTP

`socket.hpp` wraps BSD sockets and Winsock with the same move-only API. TCP
and UDP are blocking by default; `set_nonblocking` plus `Poller` supports
event loops. `SocketStream` is intended only for blocking sequential IO.

HTTP is split so protocol-only code does not include socket APIs. The parser
accepts fragmented requests/responses, `Content-Length`, chunked bodies and
pipelined messages.

### TLS

`tls.hpp` does not implement TLS; a backend does. `TlsSocket::connect(address,
host, timeout_ms, &error, &config)` does TCP connect, SNI, certificate and host
name verification (always on; TLS 1.2 minimum, ALPN `http/1.1`) and a
non-blocking handshake bounded by the timeout. `send`/`recv` follow `Socket`
semantics (0 closed, <0 error, `would_block()` when non-blocking). `TlsConfig`
overrides `ca_file`/`ca_dir`/`alpn`/`backend`; `insecure_skip_verify` exists for
tests only. Errors read "certificate verify failed: ...", "hostname mismatch",
"TLS library not available (...)", "handshake timeout", "protocol error: ...".
The public API has no OpenSSL or mbedTLS types.

Backends, chosen per connection with `TlsConfig::backend` (`Default`, `System`,
`Mbed`):

- `System`: the system OpenSSL (`libssl.so.3`, fallbacks `libssl.so`,
  `libssl.so.1.1`) loaded at run time; no build-time dependency, trust store
  from OpenSSL's default paths. Linux only.
- `Mbed`: mbedTLS 3.6 LTS (tag 3.6.7), compiled in only with `-DCT_TLS_MBEDTLS=ON`.
  CMake downloads the release tarball at configure time into the build
  directory (about 5.5 MB; no third-party code enters this repository), builds
  `mbedtls`/`mbedx509`/`mbedcrypto` with tests and programs off and
  `MBEDTLS_THREADING_C`/`PTHREAD` on, and `ct_sockets` links them and defines
  `CT_TLS_MBEDTLS`. Targets that do not use `ct_sockets` can link `ct::tls_mbedtls`.
  The trust store comes from `detail::SystemCaStore`: Linux reads the first of
  `/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`,
  `/etc/ssl/ca-bundle.pem`, `/etc/ssl/cert.pem`; Android reads every PEM file of
  `/system/etc/security/cacerts/` (untested here); `ca_file`/`ca_dir` override.
  Windows (CryptoAPI) and macOS (Security.framework) are not implemented: the
  loader returns "system CA store not implemented on this platform", so only
  `ca_file`/`ca_dir` work there.

`Default` is `System` unless the build defines `CT_TLS_DEFAULT_MBEDTLS`
(`-DCT_TLS_DEFAULT_MBEDTLS=ON` together with `CT_TLS_MBEDTLS`). Asking for `Mbed`
in a build without it fails with "TLS library not available (mbedTLS backend not
compiled in (CT_TLS_MBEDTLS))". There is no HTTP/2, session resumption or client
certificate, and Schannel, Security.framework and JNI backends do not exist.

```cpp
#include <ct/http_client.hpp>
#include <ct/http_server.hpp>

ct::HttpServer server;
server.route("GET", "/users/:id",
    [](const ct::HttpRequest &request, ct::HttpResponse &response) {
        response.text(request.param("id"));
    });
server.serve_files("/assets", "data/assets");

ct::Address address;
ct::Address::parse("127.0.0.1", 8080, address);
server.listen(address);
server.run();

ct::HttpResponse response;
ct::HttpClient::get("http://127.0.0.1:8080/users/42", response);
```

`HttpServer::run()` owns the polling loop and blocks until another thread
calls `stop()`. Alternatively, call `poll(timeout_ms)` from an existing game
or editor loop. Route handlers currently run in the polling thread, so long
jobs should be handed to an application worker pool.

A request body over the parser's limit (8 MiB by default) is answered `413 Payload Too Large`,
with the limit in the text body, and the rest of what the client sends is read and dropped
(up to 64 MiB) before the connection closes, so the client reads the answer instead of a reset.
`server.on_error([](int status, ct::StringView why, ct::HttpResponse &r) { ... })` words that
answer (a JSON-RPC server, for example, puts its own error object in it). Other malformed input
is a bare `400 Bad Request`.

## Threads

`thread.hpp` wraps pthreads on POSIX (Linux, macOS, Android, Emscripten with
`-pthread`) and `_beginthreadex` / `SRWLOCK` / `CONDITION_VARIABLE` on
Windows. `Atomic<T>` uses the GCC/Clang `__atomic` builtins or MSVC
`Interlocked*`, for 32/64-bit integers and pointers. A `Thread` joins in its
destructor; `join`/`detach` on a non-joinable thread and a failed thread
creation call `abort()` like every other invalid use in the library.

```cpp
#include <ct/threadpool.hpp>

ct::ThreadPool pool;                       // hardware_concurrency() - 1 workers
pool.submit([] { work(); });
pool.wait_all();                           // the caller runs jobs too while waiting

pool.parallel_for(0, bodies.size(), [&](std::size_t i) { integrate(bodies[i]); });
```

`parallel_for` splits the range into `4 x (workers + 1)` chunks (or `chunk`
elements each), the calling thread helps run them, and it is safe to call
from inside a job. [tests/test_thread.cpp](tests/test_thread.cpp) runs clean
under ThreadSanitizer.

## Regex

`ct::Regex` implements the syntax and semantics of Python's `re` module
(`re.ASCII` mode): groups, named groups, backreferences, lazy/possessive
quantifiers, atomic groups, lookahead/lookbehind, inline and scoped flags,
verbose mode, UTF-8 aware `.` and character classes. The API mirrors `re`:

```cpp
#include <ct/regex.hpp>

ct::Regex::Error err;
ct::Regex re = ct::Regex::compile(R"((?P<user>\w+)@(?P<host>[\w.]+))", 0, &err);
if (!re)
    printf("%s at %zu\n", err.message, err.offset);

ct::Match m;
if (re.search("mail bob@site.com now", &m))
    printf("%.*s\n", int(m["host"].size()), m["host"].data());   // site.com

re.findall(text);                         // Vector<String> of whole matches
re.finditer(text);                        // Vector<Match>
re.split(text);                           // Vector<String>, groups included like Python
re.sub(text, "\\g<host>:\\1");            // Python templates: \1, \g<name>
re.sub(text, [](const ct::Match &m) { return ct::String("x"); });
ct::Regex::escape("1+1=2?");
```

Flags: `IgnoreCase`, `Multiline`, `DotAll`, `Verbose` (`Ascii` is implied).
Positions are byte offsets. Invalid patterns return an invalid `Regex` plus
an `Error` with Python's message and offset; no exceptions.

The engine compiles to bytecode and runs a backtracking VM with an explicit
stack (no recursion). Patterns without backreferences, lookaround, atomic groups or general
counted/nullable repeats (`{n,m}` that cannot be unrolled, `(a*)*`) also get a
visited-state bitmap (as in RE2's BitState), which bounds the work to
`O(splits x text)` and removes catastrophic backtracking. Nullable bodies
under an unbounded repeat, such as `(a*)*b` or `(a?a?)*b`, still backtrack
exponentially, exactly as CPython does. The same holds for nested counted
repeats whose bodies can match the empty string, such as
`(?:(?:(|)+()*)+){3,}`: CPython is just as slow on them, and ct does not
try to be smarter.

[tests/test_regex.cpp](tests/test_regex.cpp) checks ~3000 expectations
generated by running CPython's `re` over the same patterns
([tests/gen_regex_cases.py](tests/gen_regex_cases.py) writes
`tests/regex_cases.inc`), so "same as Python" is verified rather than
promised.

Numbers from [bench/bench_regex.cpp](bench/bench_regex.cpp) on a 2 MB log
text (best of 5, `-O3 -march=native`; CPython 3.12 measured with the same
patterns and text):

| workload | ct::Regex | std::regex | CPython re |
|---|---|---|---|
| findall literal | 1.8 ms | 30 ms | 1.3 ms |
| findall `[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+` | 20 ms | 51 ms | 26 ms |
| findall `[\w.]+@[\w.]+\.com` | 43 ms | 118 ms | 39 ms |
| findall `latency=(\d+)\.(\d+)` | 4.3 ms | 31 ms | 5.8 ms |
| findall `host=(alpha\|beta\|gamma\|delta)` | 2.4 ms | 29 ms | 5.2 ms |
| findall `user=(.+?)@` | 4.1 ms | 30 ms | 5.8 ms |
| findall `(?i)HOST=ALPHA` | 2.0 ms | 33 ms | 11 ms |
| sub `\s+` | 9.0 ms | 52 ms | 48 ms |
| sub `(\w+)@(\w+)` with `\2:\1` | 62 ms | 120 ms | 69 ms |
| 100k `fullmatch` on short strings | 18 ms | 26 ms | 27 ms |
| `(x+x+)+y` on 18 x's, x1000 | 3 ms (30 x's) | 11.8 s | 12.2 s |
| compile x2000 | 2.2 ms | 67 ms | 120 ms |

Not implemented: Unicode categories (`\w` etc. are ASCII, as with
`re.ASCII`), `\N{...}`, `LOCALE`. Case folding is ASCII only.

## JsRegex

`ct::JsRegex` is an ECMAScript (ES2024) regular-expression engine, separate
from `ct::Regex`: Annex B syntax in non-`u`/`v` mode (what browsers do), strict
`u` and `v` modes, named groups, backreferences, lazy quantifiers, lookahead and
unbounded lookbehind (the body is compiled in reverse), `\p{...}` with
General_Category, Script, Script_Extensions and the binary properties of the
spec, `v`-mode set operations and nested classes, and case-insensitive matching
by simple uppercase (non-`u`) or simple case folding (`u`/`v`). Captures inside a
repeated body are reset on every iteration and an empty iteration fails once
`min` is met, as in the spec's RepeatMatcher.

```cpp
#include <ct/jsregex.hpp>

ct::JsRegex::Error err;
ct::JsRegex re = ct::JsRegex::compile(ct::StringView(R"((?<y>\d{4})-(?<m>\d\d))"),
                                      ct::JsRegex::Global, &err);   // or (const char16_t *, n, flags, &err)
if (!re)
    printf("%s\n", err.message);                // V8 wording: "Unterminated group"

std::u16string text = u"on 2024-05-06";
ct::JsCaptures caps;
if (re.exec(text.data(), text.size(), 0, false, caps) == ct::JsRegex::Matched)
    printf("%zu-%zu\n", caps.start(re.group_index("m")), caps.end());   // code unit offsets
```

`exec` takes `const char16_t *` or `const unsigned char *` (Latin-1, so ASCII
strings need no conversion); both run the same VM. `exec(s, n, start, sticky, out)`
returns `NoMatch`, `Matched` or `TooComplex`. Flags: `Global`, `IgnoreCase`,
`Multiline`, `DotAll`, `Unicode`, `UnicodeSets`, `Sticky`, `HasIndices` (only
`i m s u v` change matching; `g y d` are stored). `Limits` (`set_limits`) caps
backtracking steps and stack frames; going over returns `TooComplex` instead of
crashing (Node itself never gives up on `/(a*)*b/` over 100 000 `a`). Patterns
without backreferences, lookaround or counter loops also get a visited-state
bitmap that removes catastrophic backtracking such as `(?:a+)+b`.

Modifier groups `(?i:...)`, `(?-s:...)`, `(?ims-ims:...)` and `v`-mode classes with
strings (`\q{ab|c}`, `--` / `&&` over strings, `\p{RGI_Emoji}` and the other
properties of strings, from [tests/gen_emoji_tables.py](tests/gen_emoji_tables.py))
are supported. Unicode data
(version in `ct::detail::uni::kVersion`) is generated by
[tests/gen_unicode_tables.py](tests/gen_unicode_tables.py) from the UCD of the
Unicode version Node reports (files go to `tests/ucd/`, ignored by git).

[tests/test_jsregex.cpp](tests/test_jsregex.cpp) compares ~15000 cases with what
Node returned ([tests/gen_jsregex_cases.py](tests/gen_jsregex_cases.py) writes
`tests/jsregex_cases.inc`); [tests/fuzz_jsregex.py](tests/fuzz_jsregex.py) is a
differential fuzzer (random patterns and texts, Node against the
`ct_jsregex_cli` binary); [bench/bench_jsregex.cpp](bench/bench_jsregex.cpp) and
`bench/bench_jsregex.js` time typical page workloads.

## Unicode

`ct/unicode.hpp` (namespace `ct::unicode`) implements the two things ECMAScript
strings need beyond simple per-character tables, over UTF-16 (`const char16_t *`)
and Latin-1 (`const unsigned char *`) input:

```cpp
#include <ct/unicode.hpp>

ct::Vector<char16_t> out;
ct::unicode::to_upper(s, n, out);                    // "ß" -> "SS", "ŉ" -> "ʼN", "ﬁ" -> "FI"
ct::unicode::to_lower(s, n, out);                    // "İ" -> "i̇", Final_Sigma: "ΑΣ" -> "ας"
if (!ct::unicode::is_normalized(ct::unicode::NFC, s, n))   // quick check, no allocation unless a
    ct::unicode::normalize(ct::unicode::NFC, s, n, out);   // "maybe" character needs verifying

ct::Vector<unsigned char> o8;
ct::Vector<char16_t> o16;
bool wide = ct::unicode::to_upper(latin1, n, o8, o16);   // true: result is in o16 (ÿ -> Ÿ, µ -> Μ)
```

Case mapping is the full default mapping of the Unicode Standard: the simple
mappings of UnicodeData plus the unconditional entries of SpecialCasing.txt
(sequences of up to three code points). Language-conditional entries (`tr`, `az`,
`lt`) are left out, as in ECMAScript's `toUpperCase`/`toLowerCase`; Final_Sigma is
the one contextual rule (Σ becomes ς after a Cased letter, skipping
Case_Ignorable, when no Cased letter follows). Surrogate pairs are one code point,
lone surrogates pass through. `simple_upper`, `simple_lower` and `simple_fold`
expose the single-code-point maps (`JsRegex` uses them for `/i`).

Normalization follows UAX #15: recursive canonical or compatibility decomposition,
canonical ordering by combining class, canonical composition with blocking and
Full_Composition_Exclusion, algorithmic Hangul. `NFC_QC`/`NFD_QC`/`NFKC_QC`/`NFKD_QC`
and the combining class share one run table, so an already normalized string is
scanned once and copied (or, in `is_normalized`, not touched). The Latin-1
overloads return the result in Latin-1 when it fits (NFC always does) and in UTF-16
otherwise.

The tables (`include/ct/detail/unicode_tables.hpp`, ~420 KB of source, Unicode
17.0.0) come from [tests/gen_unicode_tables.py](tests/gen_unicode_tables.py).
[tests/test_unicode.cpp](tests/test_unicode.cpp) runs the whole of the official
`NormalizationTest.txt` (downloaded to `tests/ucd/` by the generator; the test is
skipped when the file is missing), compares ~3000 case-changing code points and
~4000 strings with Node ([tests/gen_unicode_case_cases.py](tests/gen_unicode_case_cases.py)
writes `tests/unicode_case_cases.inc`), cross-checks the Latin-1 paths and
`is_normalized` against `normalize` on random strings;
[bench/bench_unicode.cpp](bench/bench_unicode.cpp) times 10 MB inputs.

## HTML

`ct::Soup` parses HTML the way a browser does rather than the way a validator
does: it never fails. Tags that never close (`<br>`, `<img>`), tags closed
implicitly by a sibling (`<li>`, `<p>`, `<td>`), attributes without quotes,
`<` in prose, `</div>` inside a `<script>` string, mismatched end tags - all of
it parses into a usable tree. This is what `ct::Xml` cannot do, by design:
`Xml` is strict and reports an error, and real pages are not well-formed.

```cpp
#include <ct/soup.hpp>

ct::Soup soup = ct::Soup::parse(html);

soup.title();                              // <title>, trimmed
soup.getTextTrimmed();                     // page text, whitespace collapsed

const ct::Node *node = soup.selectOne("video source[src$=.m3u8]");
if (node)
    puts(node->attr("src"));               // "" when absent; attribute() gives null

for (const ct::Node *a : soup.select("a[href], [data-hls]"))
    printf("%s %s\n", a->tag.c_str(), a->getTextTrimmed().c_str());

soup.findAll("li");                        // every descendant <li>
node->closest("table");                    // nearest ancestor
node->childElements("td");                 // element children only
node->hasClass("active");                  // whole-word class match
node->html();                              // re-serialise the subtree
```

Selectors: `tag`, `#id`, `.class`, `*`, `[attr]`, `[attr=v]`, `[attr^=v]`,
`[attr$=v]`, `[attr*=v]`, `[attr~=v]`, descendant (`a b`), child (`a > b`),
union (`a, b`), and `:first-child`, `:last-child`, `:only-child`, `:empty`,
`:not(simple)`. Attribute values may be bare, `'quoted'` or `"quoted"`.
Matching runs right to left, so `div p` does not walk every `div`'s subtree.
Results come back in document order, deduplicated across a union.

A selector that does not parse matches nothing instead of aborting, because
selectors arrive from config files and text boxes rather than from source.

Tag and attribute names fold to lowercase; attribute values do not. Entities
are decoded in text and in attribute values (`&amp;`, `&#65;`, `&#x41;`, and
the named ones pages actually use); an unknown `&foo;` is left verbatim, as
browsers leave it. `<script>` and `<style>` bodies are kept as raw text and
excluded from `getText()`.

Not implemented: `:nth-child()` and the other structural pseudo-classes,
sibling combinators (`a + b`, `a ~ b`), namespaces, and the full HTML5
tree-construction algorithm (`<table>` foster parenting, the active
formatting-elements list). Parsing allocates a node per element; there is no
arena.

[tests/test_soup.cpp](tests/test_soup.cpp) covers the malformed-input cases
above alongside the well-formed ones, since those are the ones that matter.

## Building and testing

```sh
cmake -S . -B build
cmake --build build --target ct_tests ct_headers
ctest --test-dir build --output-on-failure
```

- `ct_tests` runs the GoogleTest suite (one `test_*.cpp` per header, plus
  cross-cutting limit/overflow checks).
- `ct_headers` compiles every public header standalone to make sure none of
  them silently depends on include order.
- `ct_torture` ([tests/torture.cpp](tests/torture.cpp)) runs randomized,
  seeded stress tests against the containers; used under ASan/UBSan in CI.
- `bench/` holds standalone benchmarks (`ct_bench_*` targets) comparing
  containers against their `std::` equivalents.

CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)) builds with GCC
and Clang in Debug with `-Wall -Wextra -Wpedantic -Werror`, and runs a
separate AddressSanitizer + UndefinedBehaviorSanitizer job against the test
suite and the torture test.

### One command for everything

```sh
tools/check.sh            # nostd, headers, release, abi, constfail, asan, tsan, parse
tools/check.sh --quick    # sanitizer stages without the JsRegex and Unicode suites
tools/check.sh --deep     # fuzzers with 100000 operations per seed
tools/check.sh nostd asan # only those stages
```

[tools/check.sh](tools/check.sh) prints one line per stage and exits non-zero
if any stage fails (logs under `build-check/logs`). The `nostd` stage keeps the
library off the standard library: every `std::` name and non-C `#include <...>`
in `include/`, `tests/` and `bench/` is compared with
[tools/nostd.baseline](tools/nostd.baseline), so a new use fails the check.
The fuzzers are plain tests with fixed seeds
([tests/test_fuzz.cpp](tests/test_fuzz.cpp), [tests/test_fuzz2.cpp](tests/test_fuzz2.cpp),
`CT_FUZZ_ITERS` raises the operation count) plus `ct_parsefuzz`
([tests/parsefuzz.cpp](tests/parsefuzz.cpp)), which mutates valid input for
every parser. Problems that were seen but not proven or not fixed are listed
in [docs/SUSPEITAS.md](docs/SUSPEITAS.md).
