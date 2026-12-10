# Reproducible Wii U plugin build environment.
# Versions follow the wiiu-env builder images used by the Wii U plugin ecosystem.
FROM ghcr.io/wiiu-env/devkitppc:20260225

COPY --from=ghcr.io/wiiu-env/wiiupluginsystem:20260418 /artifacts $DEVKITPRO
COPY --from=ghcr.io/wiiu-env/wiiumodulesystem:20260418 /artifacts $DEVKITPRO
COPY --from=ghcr.io/wiiu-env/libmocha:20260331 /artifacts $DEVKITPRO
COPY --from=ghcr.io/wiiu-env/libnotifications:20260404 /artifacts $DEVKITPRO
COPY --from=ghcr.io/wiiu-env/libkernel:20260331 /artifacts $DEVKITPRO

# NUSspli's downloader headers depend on the Wii U curl portlib.
RUN dkp-pacman -Sy --noconfirm wiiu-curl

WORKDIR /project
