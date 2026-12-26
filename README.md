# Astra

Linux FFXIV launcher that supports profiles, multiple accounts and [Dalamud](https://github.com/goatcorp/Dalamud)
plugins! Updates on the project can be found [on my blog](https://redstrate.com/blog/series/astra-novus-status-update/).

![Main Screenshot](https://xiv.zone/software/astra/main-screenshot.png)

## Features

* **Wine Support**: Handles downloading and launching Wine for you. Of course, you always have the option of choosing your own Wine.
* **Dalamud Support**: You can use Dalamud plugins out of the box!
* **Multiple Profiles**: Customizable per-profile settings for users that manage multiple game installations.
* **Encrypted Arguments**: Game arguments are encrypted out of the box, so we are as secure as other launchers.
* **Secure Password Storage**: Login information is encrypted using your system keychain.
* **Game Patching Support**: Can patch the game without the need to boot into the official launcher.
* **Resilient**: Astra can be used offline (assuming you have an alternative server) and is designed to be future-proof.

## Get It

Details on where to find stable releases of Astra can be found on our [homepage](https://xiv.zone/astra/install).

## Building

Currently, the only documented way to build Astra is through `flatpak-builder`:

```shell
flatpak-builder build --user --install --install-deps-from=flathub zone.xiv.astra.yml
```

Other platforms may be supported, but you're on your own.

## Contributing & Support

Submitting patches to help fix bugs or add functionality is always appreciated. Filing issues is good too, but I do this in my free time so please don't expect professional support.

I don't plan on adding any more major features, but fixing any bugs you encounter is fine.

Astra follows the [standard AI policy for all xiv.zone projects](https://xiv.zone/ai-policy): it is not allowed.

## License

![GPLv3](https://www.gnu.org/graphics/gplv3-127x51.png)

This project is licensed under the [GNU General Public License 3](LICENSE). Some code or assets may be licensed differently, please refer to the [REUSE](https://reuse.software/spec/) metadata.
