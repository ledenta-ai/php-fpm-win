# php-fpm-win

A native Windows reimplementation of **php-fpm** (FastCGI Process Manager) as a Visual Studio 2022 C++ project.

It accepts FastCGI connections from any web server (nginx, Apache, IIS, Caddy…) and executes requests through **php-cgi.exe** — the standard Windows PHP CGI binary.

---

## Architecture

```
  Web Server (nginx/Apache/IIS)
        │  FastCGI  (TCP 127.0.0.1:9000)
        ▼
  ┌─────────────────────────────────────────────┐
  │            php-fpm-win.exe                  │
  │                                             │
  │  Server (TCP accept loop)                   │
  │    │                                        │
  │    ├── ConnectionHandler (thread-per-conn)  │
  │    │       │  FastCGI protocol state machine │
  │    │       │  parseParams / stdinData        │
  │    │       ▼                                 │
  │    │   PHPRunner                             │
  │    │       │  CreateProcess(php-cgi.exe)     │
  │    │       │  env block = FCGI PARAMS        │
  │    │       │  stdin  ← FCGI STDIN            │
  │    │       │  stdout → FCGI STDOUT           │
  │    │       │  stderr → FCGI STDERR           │
  │    │                                        │
  │  ProcessPool (semaphore, pm.max_children)   │
  │  StatusServer (HTTP /status /ping)          │
  └─────────────────────────────────────────────┘
```

### Key design decisions

| Concern | Decision |
|---|---|
| Concurrency model | Thread-per-connection (clean, debuggable) |
| PHP execution | Spawn `php-cgi.exe` per request (CGI semantics) |
| stdin/stdout bridge | Anonymous Win32 pipes + two threads to avoid deadlock |
| Process limit | Counting semaphore blocks callers when pool is full |
| FastCGI multiplexing | Not supported (returns `FCGI_CANT_MPX_CONN`) |
| Socket type | TCP only (Unix sockets don't exist on Windows) |

---

## Building

### Prerequisites

- **Visual Studio 2022** with the **Desktop development with C++** workload  
  (MSVC v143 toolset, Windows SDK 10.0)
- No third-party libraries required — only Win32 API + WinSock2

### Steps

1. Open `php-fpm-win.sln` in Visual Studio 2022.
2. Select **Release | x64** (or Debug | x64).
3. **Build → Build Solution** (Ctrl+Shift+B).
4. Output: `bin\x64\Release\php-fpm-win.exe`

### Command-line build (MSBuild)

```bat
msbuild php-fpm-win.sln /p:Configuration=Release /p:Platform=x64 /m
```

---

## Installation & Usage

### 1. Install PHP for Windows

Download the **Non-thread-safe x64** PHP zip from https://windows.php.net/download/  
Extract to `C:\php\`. Confirm `C:\php\php-cgi.exe` exists.

### 2. Configure php-fpm.conf

Edit `php-fpm.conf` (place it next to the `.exe` or use `-c`):

```ini
[global]
error_log = C:\php\logs\php-fpm.log
log_level = notice

[www]
listen           = 127.0.0.1:9000
pm               = dynamic
pm.max_children  = 10
pm.start_servers = 3
pm.min_spare_servers = 2
pm.max_spare_servers = 5
php_cgi_path     = C:\php\php-cgi.exe
php_admin_value[memory_limit] = 256M
```

### 3. Validate configuration

```bat
php-fpm-win.exe -t
```

### 4. Start the server

```bat
php-fpm-win.exe
php-fpm-win.exe -c C:\php\php-fpm.conf
php-fpm-win.exe -p 0.0.0.0:9001 --php-cgi C:\php\php-cgi.exe
```

### 5. Configure nginx

```nginx
server {
    listen 80;
    root   C:/inetpub/wwwroot;
    index  index.php;

    location ~ \.php$ {
        fastcgi_pass   127.0.0.1:9000;
        fastcgi_index  index.php;
        include        fastcgi_params;
        fastcgi_param  SCRIPT_FILENAME  $document_root$fastcgi_script_name;
    }
}
```

---

## Command-Line Reference

```
php-fpm-win.exe [options]

  -c <path>           Path to php-fpm.conf
  -p <addr:port>      Override listen address:port
  --php-cgi <path>    Path to php-cgi.exe
  -t                  Test configuration and exit
  -v, --version       Print version and exit
  -h, --help          Print help
  --no-status         Disable the status/admin server
  --admin-port <N>    Admin HTTP port (default: listen_port + 1000)
```

---

## Status Endpoints

The built-in admin server (default port = FastCGI port + 1000) exposes:

| Endpoint | Description |
|---|---|
| `GET /status` | Pool statistics (text) |
| `GET /status?json` | Pool statistics (JSON) |
| `GET /ping` | Returns `pong` |

Example:

```bat
curl http://127.0.0.1:10000/status
curl http://127.0.0.1:10000/ping
```

Sample `/status` output:

```
pool:                 www
process manager:      dynamic
start time:           42s ago
accepted conn:        128
idle processes:       3
active processes:     1
total processes:      4
max active processes: 5
```

---

## Configuration Reference

All options mirror the original `php-fpm.conf`. The most important ones:

### [global]

| Key | Default | Description |
|---|---|---|
| `error_log` | `stderr` | Log file path or `stderr` |
| `log_level` | `notice` | `debug` / `info` / `notice` / `warning` / `error` |
| `pid` | `php-fpm.pid` | PID file (informational on Windows) |

### [pool_name]

| Key | Default | Description |
|---|---|---|
| `listen` | `127.0.0.1:9000` | FastCGI listen address |
| `listen.backlog` | OS default | TCP accept queue depth |
| `listen.allowed_clients` | (any) | Comma-separated allowed IPs |
| `pm` | `dynamic` | `static` / `dynamic` / `ondemand` |
| `pm.max_children` | `5` | Max concurrent php-cgi processes |
| `pm.start_servers` | `2` | Initial workers (dynamic) |
| `pm.min_spare_servers` | `1` | Minimum idle (dynamic) |
| `pm.max_spare_servers` | `3` | Maximum idle (dynamic) |
| `pm.max_requests` | `0` | Requests per worker (0 = unlimited) |
| `pm.process_idle_timeout` | `10` | Idle kill timeout (ondemand), seconds |
| `php_cgi_path` | `php-cgi.exe` | Full path to `php-cgi.exe` |
| `chdir` | (exe dir) | Working directory for php-cgi |
| `request_terminate_timeout` | `0` | Hard request timeout, seconds |
| `request_slowlog_timeout` | `0` | Slow-log threshold, seconds |
| `php_value[key]` | — | Set php.ini value (via `PHP_VALUE`) |
| `php_admin_value[key]` | — | Admin php.ini value (via `PHP_ADMIN_VALUE`) |
| `env[key]` | — | Extra environment variable for php-cgi |

---

## FastCGI Protocol Compliance

| Feature | Status |
|---|---|
| FCGI_RESPONDER role | ✅ Full |
| FCGI_GET_VALUES management record | ✅ |
| FCGI_ABORT_REQUEST | ✅ |
| FCGI_UNKNOWN_TYPE response | ✅ |
| FCGI_KEEP_CONN (sequential requests) | ✅ |
| Multiplexed concurrent requests | ❌ Returns FCGI_CANT_MPX_CONN |
| FCGI_AUTHORIZER / FCGI_FILTER roles | ❌ Returns FCGI_UNKNOWN_ROLE |
| Unix domain socket listen | ❌ Windows limitation |

---

## Running as a Windows Service

Use **NSSM** (Non-Sucking Service Manager) to run php-fpm-win as a service:

```bat
nssm install php-fpm-win "C:\php\php-fpm-win.exe"
nssm set    php-fpm-win AppParameters "-c C:\php\php-fpm.conf"
nssm set    php-fpm-win AppDirectory  "C:\php"
nssm set    php-fpm-win Start         SERVICE_AUTO_START
nssm start  php-fpm-win
```

---

## Project Structure

```
php-fpm-win/
├── php-fpm-win.sln             Visual Studio 2022 solution
├── php-fpm-win.vcxproj         C++ project (v143, x64)
├── php-fpm-win.vcxproj.filters Solution Explorer filter layout
├── php-fpm.conf                Default configuration file
├── README.md                   This file
└── src/
    ├── main.cpp                Entry point, CLI, WinSock init
    ├── FastCGI.h/.cpp          FastCGI protocol (records, params, NV encoding)
    ├── Config.h/.cpp           INI config parser (php-fpm.conf syntax)
    ├── Logger.h                Thread-safe levelled logger
    ├── ProcessPool.h/.cpp      Worker slot semaphore (pm.max_children)
    ├── PHPRunner.h/.cpp        Spawn php-cgi.exe, pipe stdin/stdout/stderr
    ├── ConnectionHandler.h/.cpp FastCGI state machine per TCP connection
    ├── Server.h/.cpp           TCP accept loop, thread dispatch
    └── StatusServer.h/.cpp     HTTP /status and /ping admin endpoints
```

---

## License

MIT License — see LICENSE file.  
Original php-fpm is licensed under the PHP License 3.01.
