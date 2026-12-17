# Real-Time Collaborative Pixel Canvas (Final Project)

Multiple users draw together on a **100 × 100 canvas** using eight colors. Each raylib client sends pixel edits over TCP and fetches the shared canvas every 200 ms.

## Task Assignment

| Member | Component | Responsibilities |
| --- | --- | --- |
| A | Server | Accept connections, manage child processes, synchronize shared memory, and handle shutdown |
| B | Desktop client | Build the drawing tools, queue edits, refresh the canvas, and reconnect after interruptions |
| C | Protocol and testing | Implement TCP framing and CRC32 in `libcanvas.a`, verify interoperability, and run load tests |

## Overall Architecture

```mermaid
flowchart LR
    A["Client A"] <-->|TCP| W1["Worker A"]
    B["Client B"] <-->|TCP| W2["Worker B"]
    subgraph S["Server"]
        M["Parent process"] -->|fork| W1
        M -->|fork| W2
        W1 <--> C["Shared canvas<br/>100 × 100 pixels"]
        W2 <--> C
    end
```

Each client has its own connection. The workers share one memory-mapped canvas protected by a process-shared mutex. If two users edit the same pixel, the last write applied by the server wins.

## Canvas Synchronization

```mermaid
sequenceDiagram
    participant A as Client A
    participant S as Server
    participant B as Client B
    A->>S: SET_PIXEL (x, y, color)
    S->>S: Update the shared pixel
    S-->>A: ACK
    loop Every 200 ms
        B->>S: GET_CANVAS
        S-->>B: ACK with 10,000 bytes
        B->>B: Redraw the canvas
    end
```

An ACK confirms the edit for Client A. Client B sees the change on its next refresh. If a connection drops, the client pauses drawing, clears pending edits, and retries every two seconds. Drawing resumes after a fresh snapshot arrives.

## Master-Worker Pattern

### Master (Parent Process)

```mermaid
flowchart LR
    A["Initialize shared canvas"] --> B["Listen for connections"]
    B --> C["Accept client"]
    C --> D["Fork one worker"]
    D --> B
```

The parent reaps exited workers. On `Ctrl+C`, it stops accepting connections, signals workers to exit, and waits for them to finish. **Restarting the server clears the canvas.**

### Worker (Child Process)

```mermaid
flowchart TD
    R["Read and validate request"] --> T{"Request type"}
    T -->|SET_PIXEL| W["Write one pixel under lock"]
    T -->|GET_CANVAS| G["Copy the canvas under lock"]
    T -->|Rejected request| E["Send ERROR"]
    W --> A["Send ACK"]
    G --> B["Send ACK with snapshot"]
    A --> R
    B --> R
    E --> R
```

## Build & Run

### Build the server and tests

Run the commands below from the repository root in an Ubuntu terminal (Linux or WSL 2). The server, stress tester, and automated tests work without raylib or a graphical desktop.

```bash
sudo apt update
sudo apt install build-essential
make -B
```

The first build uses `-B` to recompile the object files included in the repository. For later builds, run `make`. To test the server without building the GUI, run `make check`.

### Build the desktop client

The client needs **raylib 5.5** and a Linux desktop or WSLg to open a window. A fresh Git clone does not include raylib. Install the graphics dependencies first, then download raylib separately.

```bash
sudo apt install curl ca-certificates pkg-config libgl1-mesa-dev libx11-dev \
  libxrandr-dev libxi-dev libxcursor-dev libxinerama-dev
uname -m
```

If `uname -m` prints `x86_64`, download the [official raylib 5.5 Linux x86-64 release](https://github.com/raysan5/raylib/releases/tag/5.5) into the directory that `client/Makefile` checks first. Git ignores this directory.

```bash
raylib_dir=tmp/gui/raylib-5.5_linux_amd64
mkdir -p "$raylib_dir" &&
curl -fL https://github.com/raysan5/raylib/releases/download/5.5/raylib-5.5_linux_amd64.tar.gz \
  -o tmp/gui/raylib-5.5.tar.gz &&
tar -xzf tmp/gui/raylib-5.5.tar.gz -C "$raylib_dir" --strip-components=1 &&
ls "$raylib_dir/include/raylib.h" "$raylib_dir/lib/libraylib.a"
```

On other architectures, install the raylib development files for your platform instead. You can also skip the download if `pkg-config --modversion raylib` already reports a compatible system installation.

Once both files are listed or the system installation is available, build the client.

```bash
make -C client clean && make -C client
```

If you see `raylib.h: No such file or directory` or `No package 'raylib' found`, check that you ran the download commands from the repository root. The local library works without a `raylib.pc` file. The Makefile only uses `pkg-config` when it cannot find the local `libraylib.a`.

### Run Server

```bash
./server 8888
```

### Run Client

Open a second terminal in the project root. For a remote server, replace `127.0.0.1` with its IPv4 address.

```bash
./client/pixel-canvas 127.0.0.1 8888
```

Launch a second client and draw a line in either window to verify synchronization. To try the tools offline, run `./client/pixel-canvas --offline`.

| Control | Action |
| --- | --- |
| `1`–`8` | Select white, black, red, orange, yellow, green, blue, or purple |
| `P` + left drag | Draw with the pencil |
| `E` + left drag | Erase to white |
| Right-click or `I` then left-click | Sample a pixel color |
| `G` | Toggle the grid |

### Run Stress Test

**Use a separate server.** The 100-thread test overwrites all 10,000 pixels. Keep other clients off the test server during verification.

```bash
# Terminal 1
./server 8889
```

```bash
# Terminal 2
./stress_test 127.0.0.1 8889 100
```

Each thread writes one row. The test reads the canvas back and compares it with the expected pattern. A passing run reports 10,000 acknowledged writes, zero errors, and zero pixel mismatches.

### Run Automated Tests

```bash
make check
```

This runs the protocol, integration, and server checks. Use `make check-server` to run only the server checks.
