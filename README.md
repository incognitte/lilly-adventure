# Lilly Adventure

![Lilly Adventure cover](cover/cover.png)

A native C11/SDL2 port of the Atari 2600 game *Lilly Adventure*. It is
reimplemented from the ROM with the [`atari2600-sdl2-port-template`](https://github.com/incognitte/atari2600-sdl2-port-template) method. It
does not use an emulator.

## Build and run

You need a C11 compiler, `make`, and SDL2. Then run:

```sh
make
./lilly-adventure
```

## Controls

| Action | Keys |
| --- | --- |
| Move left | Left arrow / A |
| Move right | Right arrow / D |
| Jump / Fire | Space / Up / W / Z |
| Start / Reset | Enter / R |
| Toggle difficulty A/B | B |
| Quit | Q / Esc |

## Layout

```text
src/                 C11/SDL2 source
cover/               cover image and cartridge photo
Makefile             build rules
LICENSE              GNU General Public License v3.0
```

The cartridge photo is in [`cover/cartridge.jpg`](cover/cartridge.jpg).

## License

GPL-3.0. See [`LICENSE`](LICENSE).
