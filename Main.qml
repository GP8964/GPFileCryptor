import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

ApplicationWindow {
    id: window
    width: 920
    height: 700
    minimumWidth: 620
    minimumHeight: 560
    visible: true
    title: qsTr("GP File Cryptor")
    color: "#00FFFF"

    property int currentTab: 0
    property string outputFolder: StandardPaths.writableLocation(StandardPaths.DocumentsLocation)
    property string publicKey: ""
    property string privateKey: ""
    property string privatePassphrase: ""
    property var sendFiles: []
    property var receiveFiles: []
    property color mutedText: palette.placeholderText
    property bool openFolderAfterMessage: false
    property string messageOutputFolder: ""

    function showMessage(title, message, openFolderAfter, folder) {
        infoDialog.title = title
        infoDialog.text = message
        window.openFolderAfterMessage = openFolderAfter
        window.messageOutputFolder = folder || window.outputFolder
        infoDialog.open()
    }

    // Native platform dialogs keep file selection familiar on Windows, Linux and macOS.
    FileDialog {
        id: sendFileDialog
        title: qsTr("Choose files to encrypt")
        fileMode: FileDialog.OpenFiles
        onAccepted: window.sendFiles = selectedFiles
    }
    FileDialog {
        id: receiveFileDialog
        title: qsTr("Choose .enc files to decrypt")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("Encrypted files (*.enc)")]
        onAccepted: window.receiveFiles = selectedFiles
    }
    FileDialog {
        id: publicKeyDialog
        title: qsTr("Choose public key")
        nameFilters: [qsTr("Public key files (*.eid);;All files (*)")]
        onAccepted: window.publicKey = selectedFile.toString()
    }
    FileDialog {
        id: privateKeyDialog
        title: qsTr("Choose private key")
        nameFilters: [qsTr("Private key files (*.did);;All files (*)")]
        onAccepted: {
            window.privateKey = selectedFile.toString()
            crypto.rememberPrivateKey(window.privateKey)
        }
    }
    FolderDialog {
        id: outputFolderDialog
        title: qsTr("Choose output folder")
        onAccepted: window.outputFolder = selectedFolder.toString()
    }
    FolderDialog {
        id: backupFolderDialog
        title: qsTr("Choose a separate backup folder")
        onAccepted: {
            if (crypto.backupKeys(selectedFolder.toString()))
                window.showMessage(qsTr("Backup complete"), qsTr("The encrypted private key and public key were copied to the selected folder."), false)
        }
    }
    MessageDialog {
        id: infoDialog
        title: qsTr("GP File Cryptor")
        text: ""
        buttons: MessageDialog.Ok
        onAccepted: {
            if (window.openFolderAfterMessage)
                crypto.openFolder(window.messageOutputFolder)
            window.openFolderAfterMessage = false
        }
    }
    MessageDialog {
        id: backupPrompt
        title: qsTr("Back up your keys")
        text: qsTr("Your private key is protected by your passphrase. Save a backup in a separate, secure location. If you lose the key or passphrase, encrypted files cannot be recovered.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onAccepted: backupFolderDialog.open()
    }
    Dialog {
        id: generateKeyDialog
        title: qsTr("Generate RSA-3072 key pair for AES-256")
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        anchors.centerIn: parent
        ColumnLayout {
            width: 360
            Label {
                text: qsTr("The private key is encrypted with this passphrase. Use at least 12 characters and keep the passphrase with your backup.")
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            TextField {
                id: keyPassphraseField
                placeholderText: qsTr("Private-key passphrase")
                echoMode: TextInput.Password
                Layout.fillWidth: true
            }
            TextField {
                id: keyPassphraseConfirmField
                placeholderText: qsTr("Confirm passphrase")
                echoMode: TextInput.Password
                Layout.fillWidth: true
            }
        }
        onOpened: {
            keyPassphraseField.clear()
            keyPassphraseConfirmField.clear()
        }
        onAccepted: {
            if (keyPassphraseField.text !== keyPassphraseConfirmField.text) {
                window.showMessage(qsTr("Passphrases do not match"), qsTr("Enter the same passphrase in both fields."), false)
                return
            }
            crypto.generateKeyPair(keyPassphraseField.text)
            keyPassphraseField.clear()
            keyPassphraseConfirmField.clear()
        }
    }

    Connections {
        target: crypto
        function onErrorOccurred(message) {
            window.showMessage(qsTr("GP File Cryptor"), message, false)
        }
        function onOperationFinished(success, message, folder) {
            window.showMessage(success ? qsTr("Completed") : qsTr("Operation failed"), message,
                               success, folder)
        }
        function onBackupSuggested() {
            backupPrompt.open()
        }
        function onKeysChanged() {
            window.privateKey = crypto.privateKeyPath
        }
    }

    function displayPath(url) {
        // QML file dialogs return URLs; decode the local path for readable display.
        return decodeURIComponent(url.toString().replace(/^file:\/\//, ""))
    }

    // Header toolbar, not affected by switching tabs.
    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 22
            anchors.rightMargin: 18
            Label {
                text: qsTr("GP File Cryptor")
                font.pixelSize: 20
                font.bold: true
                Layout.fillWidth: true
                color: "#000000"
            }
            /*
            Label {
                text: qsTr("protecting the files you send or receive when you need.");
                color: "#000000"
            }
            */
        }
        //Toolbar background color must be set separately.
        background: Rectangle{
            id: idToolbarColor
            color: "#00FFFF"
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 16

        Label {
            text: qsTr("Protect files with your key.")
            color: "#000000"
            font.pixelSize: 25
            font.bold: true
        }
        Label {
            text: qsTr("Encrypt files for someone, or decrypt files that were sent to you.")
            color: "#000000"
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        TabBar {
            id: tabs
            Layout.fillWidth: true
            currentIndex: window.currentTab
            onCurrentIndexChanged: window.currentTab = currentIndex
            TabButton {
                text: qsTr("Send files")
                //Toolbar background color must be set separately.
                background: Rectangle{
                    id: sendFilescolor
                    color: parent.checked ? "#00FF00" : "#008000"
                }
            }
            TabButton {
                text: qsTr("Receive files")
                //Toolbar background color must be set separately.
                background: Rectangle{
                    id: receiveFilescolor
                    color: parent.checked ? "#FF80FF" : "#800080"
                }
            }
        }

        StackLayout {
            currentIndex: window.currentTab
            Layout.fillWidth: true
            Layout.fillHeight: true

            // Sender: recipient key, source files, output location, and explicit confirmation.
            ScrollView {
                id: sendScrollView
                clip: true
                // Keep both tabs' content aligned to the same viewport width.
                contentWidth: availableWidth
                ScrollBar.vertical.policy: ScrollBar.AsNeeded
                ColumnLayout {
                    width: sendScrollView.availableWidth
                    spacing: 14

                    GroupBox {
                        title: qsTr("Public key and algorithm")
                        // 1. Override the default label to change or remove the grey background
                        label: Label {
                            x: 10
                            y: 0
                            text: parent.title
                            font: control.font
                            color: control.palette.text
                            verticalAlignment: Text.AlignVCenter

                            // Change this color to "transparent" to remove the grey box entirely,
                            // or set it to match your window/container background color.
                            background: Rectangle {
                                color: "#00FF00"
                            }
                        }
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 10
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Algorithm"); Layout.preferredWidth: 110 }
                                ComboBox { model: ["AES-256"]; currentIndex: 0; Layout.fillWidth: true }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Public key"); Layout.preferredWidth: 92; Layout.alignment: Qt.AlignTop }
                                TextArea {
                                    text: window.publicKey
                                    placeholderText: qsTr("Paste a PEM public key or choose a .eid file")
                                    wrapMode: TextEdit.WrapAnywhere
                                    selectByMouse: true
                                    onTextChanged: {
                                        if (window.publicKey !== text)
                                            window.publicKey = text
                                    }
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    Layout.preferredHeight: 72
                                }
                                Button { text: qsTr("Browse…"); onClicked: publicKeyDialog.open() }
                            }
                        }
                    }

                    GroupBox {
                        title: qsTr("Files to encrypt")
                        label: Label {
                            x: 10
                            y: 0
                            text: parent.title
                            font: control.font
                            color: control.palette.text
                            verticalAlignment: Text.AlignVCenter

                            // Change this color to "transparent" to remove the grey box entirely,
                            // or set it to match your window/container background color.
                            background: Rectangle {
                                color: "#00FF00"
                            }
                        }
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.fillHeight: true
                        ColumnLayout {
                            anchors.fill: parent
                            RowLayout {
                                Label { text: qsTr("Selected files"); font.bold: true; Layout.fillWidth: true }
                                Button { text: qsTr("Add files…"); onClicked: sendFileDialog.open() }
                                Button {
                                    text: qsTr("Clear")
                                    enabled: window.sendFiles.length > 0
                                    onClicked: window.sendFiles = []
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.minimumHeight: 110
                                radius: 6
                                color: "#FFFFFF"
                                border.color: palette.mid
                                ListView {
                                    anchors.fill: parent
                                    anchors.margins: 8
                                    model: window.sendFiles
                                    clip: true
                                    delegate: Label {
                                        required property var modelData
                                        width: ListView.view.width
                                        text: window.displayPath(modelData)
                                        elide: Text.ElideMiddle
                                        padding: 5
                                    }
                                    Label {
                                        anchors.centerIn: parent
                                        visible: window.sendFiles.length === 0
                                        text: qsTr("Choose one or more files to get started")
                                        color: "#000000"
                                    }
                                }
                            }
                        }
                    }

                    GroupBox {
                        title: qsTr("Output")
                        label: Label {
                            x: 10
                            y: 0
                            text: parent.title
                            font: control.font
                            color: control.palette.text
                            verticalAlignment: Text.AlignVCenter

                            // Change this color to "transparent" to remove the grey box entirely,
                            // or set it to match your window/container background color.
                            background: Rectangle {
                                color: "#00FF00"
                            }
                        }
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        RowLayout {
                            anchors.fill: parent
                            TextField {
                                text: window.outputFolder
                                readOnly: true
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                            Button { text: qsTr("Choose folder…"); onClicked: outputFolderDialog.open() }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Item { Layout.fillWidth: true }
                        Button {
                            text: qsTr("Encrypt files")
                            enabled: window.sendFiles.length > 0 && window.publicKey.trim().length > 0 && !crypto.busy
                            highlighted: true
                            onClicked: confirmSend.open()
                        }
                    }
                }
            }

            // Receiver: allow restoring a public key from the selected private key later.
            ScrollView {
                id: receiveScrollView
                clip: true
                contentWidth: availableWidth
                ScrollBar.vertical.policy: ScrollBar.AsNeeded
                ColumnLayout {
                    width: receiveScrollView.availableWidth
                    spacing: 14

                    GroupBox {
                        title: qsTr("Your keys and algorithm")
                        label: Label {
                            x: 10
                            y: 0
                            text: parent.title
                            font: control.font
                            color: control.palette.text
                            verticalAlignment: Text.AlignVCenter

                            // Change this color to "transparent" to remove the grey box entirely,
                            // or set it to match your window/container background color.
                            background: Rectangle {
                                color: "#FF80FF"
                            }
                        }
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 10
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Algorithm"); Layout.preferredWidth: 110 }
                                ComboBox { model: ["AES-256"]; currentIndex: 0; Layout.fillWidth: true }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: qsTr("Private key"); Layout.preferredWidth: 110 }
                                TextField {
                                    text: window.privateKey.length > 0 ? window.privateKey : crypto.privateKeyPath
                                    placeholderText: qsTr("Generate or choose your .did private key")
                                    onTextEdited: window.privateKey = text
                                    onEditingFinished: crypto.rememberPrivateKey(text)
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                }
                                Button { text: qsTr("Browse…"); onClicked: privateKeyDialog.open() }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Item { Layout.preferredWidth: 110 }
                                TextField {
                                    text: window.privatePassphrase
                                    placeholderText: qsTr("Private-key passphrase")
                                    echoMode: TextInput.Password
                                    onTextEdited: window.privatePassphrase = text
                                    Layout.fillWidth: true
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Item { Layout.preferredWidth: 110 }
                                Button { text: qsTr("Generate key pair…"); onClicked: generateKeyDialog.open() }
                                Button {
                                    text: qsTr("Restore public key")
                                    enabled: (window.privateKey.length > 0 || crypto.privateKeyPath.length > 0)
                                    onClicked: crypto.restorePublicKey(window.privateKey, window.privatePassphrase)
                                }
                                Button {
                                    text: qsTr("Open key folder")
                                    enabled: crypto.publicKeyPath.length > 0
                                    onClicked: crypto.openFolder(crypto.publicKeyPath)
                                }
                                Item { Layout.fillWidth: true }
                            }
                            Label {
                                text: crypto.privateKeyPath.length > 0
                                      ? qsTr("Keys are stored in your OS user-data folder. Give the .eid public key to the sender securely.")
                                      : qsTr("Generate a protected key pair, or choose an existing .did private key.")
                                color: window.mutedText
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                        }
                    }

                    GroupBox {
                        title: qsTr("Encrypted files to decrypt")
                        label: Label {
                            x: 10
                            y: 0
                            text: parent.title
                            font: control.font
                            color: control.palette.text
                            verticalAlignment: Text.AlignVCenter

                            // Change this color to "transparent" to remove the grey box entirely,
                            // or set it to match your window/container background color.
                            background: Rectangle {
                                color: "#FF80FF"
                            }
                        }
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.fillHeight: true
                        ColumnLayout {
                            anchors.fill: parent
                            RowLayout {
                                Label { text: qsTr("Selected .enc files"); font.bold: true; Layout.fillWidth: true }
                                Button { text: qsTr("Add .enc files…"); onClicked: receiveFileDialog.open() }
                                Button {
                                    text: qsTr("Clear")
                                    enabled: window.receiveFiles.length > 0
                                    onClicked: window.receiveFiles = []
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.minimumHeight: 110
                                radius: 6
                                color: "#FFFFFF"
                                border.color: palette.mid
                                ListView {
                                    anchors.fill: parent
                                    anchors.margins: 8
                                    model: window.receiveFiles
                                    clip: true
                                    delegate: Label {
                                        required property var modelData
                                        width: ListView.view.width
                                        text: window.displayPath(modelData)
                                        elide: Text.ElideMiddle
                                        padding: 5
                                    }
                                    Label {
                                        anchors.centerIn: parent
                                        visible: window.receiveFiles.length === 0
                                        text: qsTr("Choose encrypted .enc files to get started")
                                        color: "#000000"
                                    }
                                }
                            }
                        }
                    }

                    GroupBox {
                        title: qsTr("Output")
                        label: Label {
                            x: 10
                            y: 0
                            text: parent.title
                            font: control.font
                            color: control.palette.text
                            verticalAlignment: Text.AlignVCenter

                            // Change this color to "transparent" to remove the grey box entirely,
                            // or set it to match your window/container background color.
                            background: Rectangle {
                                color: "#FF80FF"
                            }
                        }
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        RowLayout {
                            anchors.fill: parent
                            TextField { text: window.outputFolder; readOnly: true; Layout.fillWidth: true; Layout.minimumWidth: 0 }
                            Button { text: qsTr("Choose folder…"); onClicked: outputFolderDialog.open() }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Item { Layout.fillWidth: true }
                        Button {
                            text: qsTr("Decrypt files")
                            enabled: window.receiveFiles.length > 0
                                     && (window.privateKey.length > 0 || crypto.privateKeyPath.length > 0)
                                     && !crypto.busy
                            highlighted: true
                            onClicked: confirmReceive.open()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: confirmSend
        title: qsTr("Encrypt selected files?")
        modal: true
        standardButtons: Dialog.Yes | Dialog.No
        anchors.centerIn: parent
        Label { text: qsTr("The selected files will be encrypted for the chosen recipient and saved in the output folder."); wrapMode: Text.WordWrap }
        onAccepted: crypto.encryptFiles(window.sendFiles, window.outputFolder, window.publicKey)
    }
    Dialog {
        id: confirmReceive
        title: qsTr("Decrypt selected files?")
        modal: true
        standardButtons: Dialog.Yes | Dialog.No
        anchors.centerIn: parent
        Label { text: qsTr("The selected .enc files will be decrypted using your private key and saved in the output folder."); wrapMode: Text.WordWrap }
        onAccepted: {
            crypto.decryptFiles(window.receiveFiles, window.outputFolder,
                                window.privateKey, window.privatePassphrase)
            window.privatePassphrase = ""
        }
    }
}
