# NUSspli test dependency

This development branch pins the upstream NUSspli source as a Git submodule.

- Upstream: https://github.com/V10lator/NUSspli
- Pinned revision: `80be5b85983d52655b6e2a1a67beb39fa38f5229`
- Submodule path: `third_party/NUSspli`
- Upstream branch at pin time: `master`

## Clone the test branch

```sh
git clone --branch dev/nusspli-test --recurse-submodules https://github.com/NullButTrying/eshop-u.git
cd eshop-u
```

If already cloned without submodules:

```sh
git submodule update --init --recursive
```

## Testing notes

NUSspli is included unmodified as an upstream project in its own submodule. It is not yet merged into the eShop-U applet or linked into eShop-U's build. Build and test it using the upstream instructions in `third_party/NUSspli/README.md`.

This pin makes testing reproducible. Update it deliberately after reviewing upstream changes and compatibility with the Wii U toolchain.
