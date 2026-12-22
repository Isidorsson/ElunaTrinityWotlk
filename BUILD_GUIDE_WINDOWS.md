# ElunaTrinityWotlk (3.3.5a) - Windows Build Guide

## Required Tools & Software

| # | Software | Version | Download | Your Install Path |
|---|----------|---------|----------|--------------------|
| 1 | **Visual Studio 2022** Community | 17.4+ | [Download](https://visualstudio.microsoft.com/downloads/) | Default |
| 2 | **CMake** | 4.2.3 | [Download](https://cmake.org/download/) | `C:\Program Files\CMake` |
| 3 | **Git** | any | [Download](https://git-scm.com/download/win) | Default |
| 4 | **Boost** (prebuilt MSVC 14.3 x64) | 1.90 | [Download](https://sourceforge.net/projects/boost/files/boost-binaries/) | `C:\local\boost_1_90_0` |
| 5 | **OpenSSL** Win64 full (NOT "Light") | 3.6.1 | [Download](https://slproweb.com/products/Win32OpenSSL.html) | `C:\Program Files\OpenSSL-Win64` |
| 6 | **MariaDB Connector/C** x64 | 10.8.8+ | [Download](https://mariadb.com/downloads/connectors/connectors-data-access/c-connector/) | `C:\Program Files\MariaDB\MariaDB Connector C 64-bit` |

> MariaDB Connector/C is only needed for compile-time headers/libs. The actual database server runs in Docker.

### Visual Studio 2022 Workload

When installing, select **"Desktop development with C++"**. This gives you:
- MSVC v143 compiler
- Windows SDK
- C++ CMake tools

---

## Your Paths

| What | Path |
|------|------|
| Source code | `F:\worldOfWarcraftStuff\MyServer\ElunaTrinityWotlk` |
| Build directory | `F:\worldOfWarcraftStuff\MyServer\Trinitycore-build` |
| Boost | `C:\local\boost_1_90_0` |
| OpenSSL | `C:\Program Files\OpenSSL-Win64` |
| MariaDB Connector | `C:\Program Files\MariaDB\MariaDB Connector C 64-bit` |

---

## Step 1: CMake GUI Configuration

1. Open **CMake GUI**
2. Set paths:
   - **Where is the source code:** `F:\worldOfWarcraftStuff\MyServer\ElunaTrinityWotlk`
   - **Where to build the binaries:** `F:\worldOfWarcraftStuff\MyServer\Trinitycore-build`
3. Click **"Add Entry"** three times to add:

| Name | Type | Value |
|------|------|-------|
| `BOOST_ROOT` | `PATH` | `C:\local\boost_1_90_0` |
| `OPENSSL_ROOT_DIR` | `PATH` | `C:\Program Files\OpenSSL-Win64` |
| `MYSQL_ROOT_DIR` | `PATH` | `C:\Program Files\MariaDB\MariaDB Connector C 64-bit` |

4. Click **Configure**
5. Select generator: **Visual Studio 17 2022**, platform: **x64**
6. Wait for configure to finish (ignore "Boost toolset is unknown" warnings -- harmless)
7. Verify these options are set:
   - `ELUNA` = ON
   - `SERVERS` = ON
   - `TOOLS` = ON
   - `SCRIPTS` = static
8. Click **Generate**
9. Click **Open Project** (opens Visual Studio)

### If CMake fails with stale cache

If you see errors about `CMakeCache.txt` referencing a different drive/path:
1. Close CMake GUI
2. **Delete everything** inside the build directory (`Trinitycore-build\`)
3. Start over from step 1

---

## Step 2: Build in Visual Studio 2022

Once the `.sln` file is generated and Visual Studio opens:

### 2a. Set Build Configuration

1. In the toolbar at the top, find the **Solution Configurations** dropdown (says "Debug" by default)
2. Change it to **RelWithDebInfo**
3. Make sure the **Solution Platforms** dropdown says **x64**

### 2b. Build the Solution

1. In **Solution Explorer** (right panel), right-click on **Solution 'TrinityCore'** (the top item)
2. Click **Build Solution** (or press `Ctrl+Shift+B`)
3. Wait for the build to complete -- this takes a while on first build
4. Check the **Output** window at the bottom for errors
5. It should end with something like `Build: XX succeeded, 0 failed`

### 2c. Install (copy binaries to output)

1. In Solution Explorer, find the **INSTALL** project
2. Right-click **INSTALL** > **Build**
3. This copies the compiled `.exe` files and configs to the install prefix you set in CMake

### Build Configurations Explained

| Config | Use |
|--------|-----|
| **RelWithDebInfo** | Recommended -- optimized + debug symbols for crash logs |
| **Release** | Maximum optimization, no debug info |
| **Debug** | Full debug, slow -- only for development/debugging |

---

## Step 3: Post-Build - Copy Runtime DLLs

Copy these DLLs to the directory containing your built `worldserver.exe` and `authserver.exe`:

| DLL | Copy From |
|-----|-----------|
| `libmariadb.dll` | `C:\Program Files\MariaDB\MariaDB Connector C 64-bit\lib\` |
| `libssl-3-x64.dll` | `C:\Program Files\OpenSSL-Win64\bin\` |
| `libcrypto-3-x64.dll` | `C:\Program Files\OpenSSL-Win64\bin\` |
| `legacy.dll` | `C:\Program Files\OpenSSL-Win64\bin\` |

> The `lua52.dll` is built automatically and should already be in the output directory.

---

## CMake Options Reference

| Option | Default | Description |
|--------|---------|-------------|
| `SERVERS` | ON | Build worldserver and authserver |
| `TOOLS` | ON | Build map/vmap/mmap extractors |
| `ELUNA` | ON | Build Eluna Lua Engine |
| `SCRIPTS` | `static` | Script linking (`none`, `static`, `dynamic`) |
| `USE_COREPCH` | ON | Precompiled headers for core (faster rebuilds) |
| `USE_SCRIPTPCH` | ON | Precompiled headers for scripts |
| `LUA_VERSION` | `lua52` | Lua version: `lua51`, `lua52`, `lua53`, `lua54`, `luajit` |
| `COPY_CONF` | ON | Copy `.conf.dist` files to output |
| `WITH_COREDEBUG` | OFF | Extra debug logging |
| `CMAKE_INSTALL_PREFIX` | varies | Where `INSTALL` copies built files to |

---

## Rebuilding After Code Changes

If you modify source code and want to rebuild:

1. Open Visual Studio (or reopen the `.sln` from the build directory)
2. Make sure config is still **RelWithDebInfo** / **x64**
3. `Ctrl+Shift+B` to build (only recompiles changed files)
4. Right-click **INSTALL** > **Build** to copy updated binaries

If you pull new source from git or change CMake options:
1. Re-run **Configure** + **Generate** in CMake GUI
2. Visual Studio will prompt to reload the solution -- click **Reload All**
3. Build again

---

## Bundled Dependencies (no manual install needed)

These live in `dep/` and are built automatically by CMake:

Zlib, Bzip2, G3DLite, Recast Navigation, Jemalloc, Argon2, GSOAP, libmpq, fmt, SFMT, UTF8CPP, efsw, Catch2, Lua/LuaJIT

---

## Quick Checklist

- [ ] Visual Studio 2022 with C++ Desktop workload
- [ ] CMake installed
- [ ] Git installed
- [ ] Boost 1.90 at `C:\local\boost_1_90_0`
- [ ] OpenSSL 3.x at `C:\Program Files\OpenSSL-Win64`
- [ ] MariaDB Connector/C at `C:\Program Files\MariaDB\MariaDB Connector C 64-bit`
- [ ] CMake GUI: added `BOOST_ROOT`, `OPENSSL_ROOT_DIR`, `MYSQL_ROOT_DIR`
- [ ] CMake Configure + Generate succeeded
- [ ] Visual Studio: built in RelWithDebInfo x64
- [ ] INSTALL project built
- [ ] Runtime DLLs copied to server directory
- [ ] Database running (Docker) and populated

---

## Useful Links

- [TrinityCore Wiki](https://trinitycore.info/)
- [ElunaTrinityWotlk GitHub](https://github.com/ElunaLuaEngine/ElunaTrinityWotlk)
- [Eluna API Docs](https://elunaluaengine.github.io/)
- [TrinityCore Discord](https://discord.trinitycore.org/)
- [Boost Prebuilt Binaries](https://sourceforge.net/projects/boost/files/boost-binaries/)
- [OpenSSL for Windows](https://slproweb.com/products/Win32OpenSSL.html)
- [MariaDB Connector/C](https://mariadb.com/downloads/connectors/connectors-data-access/c-connector/)
- [CMake Downloads](https://cmake.org/download/)
