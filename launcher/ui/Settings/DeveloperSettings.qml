// SPDX-FileCopyrightText: 2023 Joshua Goins <josh@redstrate.com>
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Layouts

import org.kde.kirigami as Kirigami
import org.kde.kirigamiaddons.formcard as FormCard

import zone.xiv.astra

import "../Components"

FormCard.FormCardPage {
    id: page

    title: i18nc("@title:window", "Developer Settings")

    FormCard.FormHeader {
        title: i18n("Patching")
    }

    FormCard.FormCard {
        Layout.fillWidth: true

        FormCard.FormCheckDelegate {
            id: keepPatchesDelegate

            text: i18n("Keep Patches")
            description: i18n("Do not delete patches after they're used. Astra will not download patch data, if found.")
            checked: LauncherCore.config.keepPatches
            onCheckedChanged: {
                LauncherCore.config.keepPatches = checked;
                LauncherCore.config.save();
            }
        }
    }

    FormCard.FormHeader {
        title: i18n("Launching")
    }

    FormCard.FormCard {
        Layout.fillWidth: true

        FormCard.FormCheckDelegate {
            id: encryptArgDelegate

            text: i18n("Encrypt Game Arguments")
            description: i18n("Disable encryption if you want to inspect the raw arguments passed to the game.")
            checked: LauncherCore.config.encryptArguments
            onCheckedChanged: {
                LauncherCore.config.encryptArguments = checked;
                LauncherCore.config.save();
            }
        }

        FormCard.FormDelegateSeparator {
            above: encryptArgDelegate
            below: environmentVariablesDelegate
        }

        FormCard.FormTextFieldDelegate {
            id: environmentVariablesDelegate

            label: i18n("Additional Environment Variables")
            text: LauncherCore.config.environmentVariables
            placeholderText: "MY_CUSTOM_VAR=1;MY_CUSTOM_VAR=2;"
            onTextChanged: {
                LauncherCore.config.environmentVariables = text;
                LauncherCore.config.save();
            }
        }
    }

    FormCard.FormHeader {
        title: i18n("Servers")
    }

    FormCard.FormCard {
        Layout.fillWidth: true

        FormCard.FormTextFieldDelegate {
            id: dalamudServerDelegate

            label: i18n("Dalamud Distribution Server")
            text: LauncherCore.config.dalamudDistribServer
            onTextChanged: {
                LauncherCore.config.dalamudDistribServer = text;
                LauncherCore.config.save();
            }
        }

        FormCard.FormDelegateSeparator {
            above: dalamudServerDelegate
            below: benchmarkUrlDelegate
        }

        FormCard.FormTextFieldDelegate {
            id: benchmarkUrlDelegate

            label: i18n("Benchmark URL")
            text: LauncherCore.config.benchmarkURL
            onTextChanged: {
                LauncherCore.config.benchmarkURL = text;
                LauncherCore.config.save();
            }
        }
    }
}
