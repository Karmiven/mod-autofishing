# mod-autofishing

Auto-fishing module for [AzerothCore](https://github.com/azerothcore/azerothcore-wotlk) 3.3.5a.

## Features

- Automatic fishing: cast your rod once and the module takes over
- Fixed bobber timer (configurable, default 14 sec)
- Visual splash delay before catching (configurable)
- Auto-loot caught fish directly to inventory
- Auto-recast after each catch
- Fishing skill levels up normally
- Stops on movement, combat, death, or full bags
- Per-player toggle via `.autofish` command
- Fully configurable via `.conf` file

## Installation

1. Clone into your AzerothCore `modules/` directory:

```bash
cd modules
git clone https://github.com/Karmiven/mod-autofishing.git
```

2. Re-run CMake and rebuild:

```bash
cd build
cmake ..
make -j$(nproc)
make install
```

3. Copy `mod_autofishing.conf.dist` from `conf/` to your server's config directory and rename to `mod_autofishing.conf`.

## Configuration

| Option | Default | Description |
|---|---|---|
| `AutoFishing.Enable` | `1` | Enable/disable the module |
| `AutoFishing.BobberActivateSec` | `14` | Seconds before bobber activates (max 17) |
| `AutoFishing.RecastDelayMs` | `1500` | Delay before recasting (ms) |
| `AutoFishing.CatchDelayMs` | `2000` | Delay between splash and catch (ms) |

## Commands

| Command | Permission | Description |
|---|---|---|
| `.autofish` | Player | Toggle auto-fishing on/off |

## Usage

1. Enable the module (enabled by default)
2. Equip a fishing rod
3. Cast fishing near water
4. The module handles the rest — sit back and watch

Type `.autofish` to toggle it off/on at any time.
