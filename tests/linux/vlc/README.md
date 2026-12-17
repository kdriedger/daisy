# VLC on the Linux w64 layer

The pieces here are the VLC-specific test support for running the Windows VLC build
(3.0.12) under `w64/linux`.

## dialogs_stub.c

VLC's `skins2` interface refuses to start without a module that provides the
`dialogs provider` capability; in a normal Windows build the Qt interface is that
provider. This small plugin supplies it without Qt: generic open/save requests go
to the runtime's `comdlg32`, everything else is ignored.

Build it against a VLC 3.0.12 source tree with the Windows target that the repo's
tests already use:

```sh
VLC_SRC=/tmp/vlc-3.0.12
zig cc -target x86_64-windows-gnu -O1 -D__PLUGIN__ -DMODULE_STRING='"dialogs_stub"' \
    -I"$VLC_SRC/include" -c dialogs_stub.c -o dialogs_stub.obj
zig cc -target x86_64-windows-gnu -shared -o libdialogs_stub_plugin.dll \
    dialogs_stub.obj -lcomdlg32
```

Put the DLL next to `vlc.exe` (and a copy under `plugins/gui/`) and add
`libdialogs_stub_plugin.dll` to `DAISY_DLLS` when building the VLC runner.
