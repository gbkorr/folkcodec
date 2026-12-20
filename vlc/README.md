# fkc plugin for VLC

A plugin for VLC 3.0 that plays `.fkc` files. It shows the duration, and you can
seek and pause. The plugin contains its own copy of libfkc, so nothing else
needs installing.

It is a VLC *demux* module. It reads the whole `.fkc` file into memory, decodes it
with libfkc and gives VLC 16 kHz mono audio as 32-bit float PCM. Seeking is accurate
to the sample.

## Building

You need VLC 3.0.x with its plugin development files (`pkg-config vlc-plugin` must
work), CMake 3.16 or newer and GCC or Clang.

| distribution | package with the development files |
|---|---|
| Arch | `vlc` (included) |
| Debian, Ubuntu | `libvlccore-dev` |
| Fedora (RPM Fusion) | `vlc-devel` |

From the root of the repository:

```sh
cmake -S vlc -B build/vlc
cmake --build build/vlc
```

The result is `build/vlc/libfkc_plugin.so`. VLC 4 changed its plugin interface and
cannot use this plugin: CMake stops with an error if it finds VLC 4.

## Installing

**For all users** (needs root). This copies the plugin into VLC's `demux` directory,
`$(pkg-config --variable=pluginsdir vlc-plugin)/demux`:

```sh
sudo cmake --install build/vlc
```

VLC keeps a cache of its plugins in `plugins.dat`. It also finds plugins that are
not in the cache, so you don't have to update it. Updating it makes VLC start a
little faster:

```sh
sudo /usr/lib/vlc/vlc-cache-gen /usr/lib/vlc/plugins
```

On Debian and Ubuntu the path is `/usr/lib/x86_64-linux-gnu/vlc/`. Arch's `vlc`
package updates the cache whenever a package installs a plugin, but not when you
install one with CMake.

**For one user** (no root). VLC 3 has no plugin directory for each user. It loads
plugins from its own directory and from the directories listed in the
`VLC_PLUGIN_PATH` environment variable:

```sh
cmake -S vlc -B build/vlc -DFKC_VLC_PLUGIN_DIR=$HOME/.local/lib/vlc/plugins
cmake --install build/vlc
export VLC_PLUGIN_PATH=$HOME/.local/lib/vlc/plugins   # e.g. in ~/.profile
```

To make the variable reach VLC when you start it from a desktop menu, set it in
`~/.profile` (or your desktop's environment settings) and log in again. Without a
cache in that directory, VLC logs the debug warning `cannot read .../plugins.dat`.
The warning is harmless. To make it go away, run
`/usr/lib/vlc/vlc-cache-gen $HOME/.local/lib/vlc/plugins`.

To try the plugin without installing it, run
`VLC_PLUGIN_PATH=build/vlc vlc file.fkc`.

## Checking that VLC found it

```sh
$ vlc --list | grep fkc
  fkc                    fkc parametric audio demuxer and decoder
```

In the GUI, the plugin is listed under Tools › Plugins and extensions › Plugins.
While a file plays, `vlc -vv file.fkc` logs `using demux module "fkc"` and a line
that describes the stream:

```
fkc demux debug: fkc stream: K = 16, 618 frames, 12.3 s, 2.01 kbit/s (libfkc 1.2.1)
```

## Options

| option | default | |
|---|---|---|
| `--fkc-noise-gain DB` | 0 | gain of the synthesised noise layer, −60 … 12 dB. 0 is the reference output; −60 turns the noise off and plays only the partials (like `fkc decode --noise-gain -inf`). |

In the GUI: Tools › Preferences › Show settings: All › Input / Codecs › Demuxers ›
fkc. VLC reads the option when it opens a file.

## Behaviour and limitations

- **Truncated files** play their complete frames, as `fkc decode` does. VLC logs a
  warning.
- **Damaged or hostile files.** The plugin checks the 11-byte header before it reads
  anything else. It refuses a header whose decoder would need more than 512 MiB
  (`nframes × (5·K + 22)` bytes). Every stream at the encoder's default 2 kbit/s
  (K = 16) is under that limit, up to the format's maximum of 23 hours; at 4 kbit/s
  (K = 32), up to about 16 hours. It also refuses files
  over 128 MiB. If the plugin refuses a file, VLC tries its other demuxers, which
  normally play nothing.
- **Only whole files.** The decoder needs the whole stream before it can start. A
  network stream therefore plays only after it has been downloaded completely.
- **The codec shows as PCM.** The decoding happens in the demuxer, so Tools › Codec
  Information shows the codec as 32-bit float PCM (`f32l`), 16 kHz mono, and the
  track's description as "fkc". The bit rate shown there is the bit rate of the fkc
  file.
- **Metadata.** fkc files have no tags, so VLC shows the file name.
- **Seeking.** A seek fast-forwards the synthesis without rendering the skipped
  audio. The audio after a seek matches a decode from the beginning to within
  rounding (by at most 2·10⁻⁸ in tests).

## Binaries and compatibility

The plugin interface is stable within VLC 3.0. Every 3.0.x release looks for the same
entry point (`vlc_entry__3_0_0f`), and the structures the plugin uses don't change
within 3.0. A plugin built against any 3.0.x therefore loads in any other 3.0.x
on the same OS and architecture.

- **Linux.** Build from source, as above. The plugin needs only `libvlccore.so.9`,
  libc and libm. But a binary built on a current distribution needs that
  distribution's glibc or newer: a build on Arch in December 2026 needs glibc 2.38.
  VLC installed as a Flatpak or Snap loads plugins only from inside its sandbox, so
  the install steps above do not reach it.
- **Windows and macOS** use the official VLC builds, which all share one layout, so
  prebuilt binaries are the realistic way to distribute the plugin there. They are
  not built yet. Windows is on the to-do list; it should be tested on a real machine
  first. On macOS, code signing may also decide whether `VLC.app` loads a plugin
  it did not ship with.

## Licence

MIT, like libfkc (see [`../libfkc/LICENSE`](../libfkc/LICENSE)). The plugin
declares its licence through VLC's `VLC_MODULE_LICENSE` metadata. VLC 3 does not
check plugin licences, and a plugin under the MIT licence may link VLC's
LGPL-2.1+ core library.
