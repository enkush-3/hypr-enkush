import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    width: 1920
    height: 1080
    color: config.bgColor ? config.bgColor : "#0F111E"

    readonly property color primaryColor: config.primaryColor ? config.primaryColor : "#7C3AED"
    readonly property color primarySoft: config.primarySoftColor ? config.primarySoftColor : "#935DF2"
    readonly property color primaryBright: config.primaryBrightColor ? config.primaryBrightColor : "#A78BFA"
    readonly property color onPrimary: config.onPrimaryColor ? config.onPrimaryColor : "#FFFFFF"
    readonly property color mantleColor: config.mantleColor ? config.mantleColor : "#0B0D18"
    readonly property color surfaceColor: config.surfaceColor ? config.surfaceColor : "#171B2E"
    readonly property color surfaceAlt: config.surfaceAltColor ? config.surfaceAltColor : "#1F243D"
    readonly property color overlayColor: config.overlayColor ? config.overlayColor : "#2B3252"
    readonly property color textColor: config.textColor ? config.textColor : "#F1F5F9"
    readonly property color subtextColor: config.subtextColor ? config.subtextColor : "#94A3B8"
    readonly property color criticalColor: config.criticalColor ? config.criticalColor : "#EF4444"
    readonly property string mainFont: config.fontFamily ? config.fontFamily : "JetBrainsMono Nerd Font"

    property int userIndex: (typeof userModel !== "undefined" && userModel.lastIndex >= 0) ? userModel.lastIndex : 0
    property int sessionIndex: (typeof sessionModel !== "undefined" && sessionModel.lastIndex >= 0) ? sessionModel.lastIndex : 0
    property bool sessionPopupOpen: false
    property bool powerPopupOpen: false
    property string errorMessage: ""
    property date currentTime: new Date()

    function currentUsername() {
        if (typeof userModel !== "undefined" && userModel.rowCount() > 0) {
            return userModel.data(userModel.index(userIndex, 0), Qt.UserRole + 1) || "user";
        }
        return "user";
    }

    function currentUserIcon() {
        if (typeof userModel !== "undefined" && userModel.rowCount() > 0) {
            return userModel.data(userModel.index(userIndex, 0), Qt.UserRole + 4) || "";
        }
        return "";
    }

    function doLogin() {
        if (typeof sddm !== "undefined") {
            errorMessage = "";
            sddm.login(currentUsername(), passwordInput.text, sessionIndex);
        }
    }

    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: root.currentTime = new Date()
    }

    Connections {
        target: (typeof sddm !== "undefined") ? sddm : null
        function onLoginFailed() {
            root.errorMessage = "Incorrect password";
            passwordInput.text = "";
            passwordInput.forceActiveFocus();
        }
    }

    // Aurora background (falls back seamlessly to procedural dark aurora canvas).
    Image {
        id: bgImage
        anchors.fill: parent
        source: config.background || ""
        fillMode: Image.PreserveAspectCrop
        visible: status === Image.Ready
    }

    Canvas {
        id: auroraCanvas
        anchors.fill: parent
        visible: !bgImage.visible
        onPaint: {
            var ctx = getContext("2d");
            var w = width;
            var h = height;
            var bgGrad = ctx.createLinearGradient(0, 0, 0, h);
            bgGrad.addColorStop(0.0, "#0A0C1B");
            bgGrad.addColorStop(0.6, "#13142C");
            bgGrad.addColorStop(1.0, "#0B0D18");
            ctx.fillStyle = bgGrad;
            ctx.fillRect(0, 0, w, h);

            var glow1 = ctx.createRadialGradient(w * 0.5, h * 0.34, 40, w * 0.5, h * 0.34, w * 0.42);
            glow1.addColorStop(0.0, Qt.rgba(root.primaryColor.r, root.primaryColor.g, root.primaryColor.b, 0.45));
            glow1.addColorStop(0.6, Qt.rgba(root.primarySoft.r, root.primarySoft.g, root.primarySoft.b, 0.14));
            glow1.addColorStop(1.0, "transparent");
            ctx.fillStyle = glow1;
            ctx.fillRect(0, 0, w, h);

            // Subtle distant ridge silhouettes matching wlogout.jpeg.
            ctx.fillStyle = "#0D1020";
            ctx.beginPath();
            ctx.moveTo(0, h);
            ctx.lineTo(0, h * 0.72);
            ctx.lineTo(w * 0.14, h * 0.66);
            ctx.lineTo(w * 0.28, h * 0.75);
            ctx.lineTo(w * 0.44, h * 0.69);
            ctx.lineTo(w * 0.64, h * 0.77);
            ctx.lineTo(w * 0.84, h * 0.67);
            ctx.lineTo(w, h * 0.74);
            ctx.lineTo(w, h);
            ctx.closePath();
            ctx.fill();
        }
    }

    // Center hero stack: slanted clock, date pill, avatar with < > arrows, password input.
    Column {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -20
        spacing: 24

        // Slanted clock banner + overlapping date pill.
        Item {
            width: 560
            height: 178
            anchors.horizontalCenter: parent.horizontalCenter

            Canvas {
                anchors.fill: parent
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.clearRect(0, 0, width, height);
                    var skew = 48;
                    var x1 = 56 + skew;
                    var x2 = width - 40;
                    var y1 = 14;
                    var y2 = 142;

                    var grad = ctx.createLinearGradient(x1, y1, x2, y2);
                    grad.addColorStop(0.0, root.primaryColor);
                    grad.addColorStop(1.0, root.primarySoft);

                    ctx.fillStyle = grad;
                    ctx.beginPath();
                    ctx.moveTo(x1, y1);
                    ctx.lineTo(x2, y1);
                    ctx.lineTo(x2 - skew, y2);
                    ctx.lineTo(x1 - skew, y2);
                    ctx.closePath();
                    ctx.fill();

                    ctx.strokeStyle = root.primaryBright;
                    ctx.lineWidth = 2;
                    ctx.stroke();

                    // Decorative outer parallel slash lines.
                    ctx.strokeStyle = Qt.rgba(root.primaryBright.r, root.primaryBright.g, root.primaryBright.b, 0.75);
                    ctx.lineWidth = 3;
                    ctx.beginPath();
                    ctx.moveTo(x1 - 18, y1 + 8);
                    ctx.lineTo(x1 - skew - 18, y2 - 8);
                    ctx.moveTo(x2 + 18, y1 + 8);
                    ctx.lineTo(x2 - skew + 18, y2 - 8);
                    ctx.stroke();
                }
            }

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: 24
                text: Qt.formatTime(root.currentTime, "HH:mm")
                font.family: root.mainFont
                font.pixelSize: 82
                font.weight: Font.ExtraBold
                color: root.onPrimary
            }

            Rectangle {
                width: 196
                height: 36
                radius: 8
                color: root.mantleColor
                border.color: root.primarySoft
                border.width: 1
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 12

                Text {
                    anchors.centerIn: parent
                    text: Qt.formatDate(root.currentTime, "ddd, MMM dd")
                    font.family: root.mainFont
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    color: root.textColor
                }
            }
        }

        // Glowing circular avatar with < and > user-switcher arrows.
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 28

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "<"
                font.family: root.mainFont
                font.pixelSize: 32
                color: root.primaryBright
                opacity: (typeof userModel !== "undefined" && userModel.rowCount() > 1) ? 0.95 : 0.35

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -10
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (typeof userModel !== "undefined" && userModel.rowCount() > 0) {
                            root.userIndex = (root.userIndex - 1 + userModel.rowCount()) % userModel.rowCount();
                        }
                    }
                }
            }

            Rectangle {
                width: 128
                height: 128
                radius: 64
                color: root.surfaceColor
                border.width: 4
                border.color: root.primaryBright

                Image {
                    id: avatarImg
                    anchors.fill: parent
                    anchors.margins: 4
                    source: root.currentUserIcon()
                    fillMode: Image.PreserveAspectCrop
                    visible: status === Image.Ready
                }

                Text {
                    anchors.centerIn: parent
                    text: "󰀄"
                    font.family: root.mainFont
                    font.pixelSize: 64
                    color: root.textColor
                    visible: avatarImg.status !== Image.Ready
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: ">"
                font.family: root.mainFont
                font.pixelSize: 32
                color: root.primaryBright
                opacity: (typeof userModel !== "undefined" && userModel.rowCount() > 1) ? 0.95 : 0.35

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -10
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (typeof userModel !== "undefined" && userModel.rowCount() > 0) {
                            root.userIndex = (root.userIndex + 1) % userModel.rowCount();
                        }
                    }
                }
            }
        }

        // Username under avatar.
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.currentUsername()
            font.family: root.mainFont
            font.pixelSize: 20
            font.weight: Font.Bold
            color: root.textColor
        }

        // Rounded dark password input with lock icon and primary submit button.
        Rectangle {
            width: 340
            height: 50
            radius: 12
            color: Qt.rgba(root.surfaceColor.r, root.surfaceColor.g, root.surfaceColor.b, 0.92)
            border.color: root.errorMessage.length > 0 ? root.criticalColor : root.primaryBright
            border.width: 2
            anchors.horizontalCenter: parent.horizontalCenter

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 5
                spacing: 10

                Text {
                    text: "󰌾"
                    font.family: root.mainFont
                    font.pixelSize: 16
                    color: root.subtextColor
                }

                TextField {
                    id: passwordInput
                    Layout.fillWidth: true
                    echoMode: TextInput.Password
                    focus: true
                    color: root.textColor
                    placeholderText: "Enter password..."
                    placeholderTextColor: root.subtextColor
                    font.family: root.mainFont
                    font.pixelSize: 14
                    background: Item {}
                    onAccepted: root.doLogin()
                }

                Rectangle {
                    width: 44
                    height: 40
                    radius: 8
                    color: root.primaryColor

                    Text {
                        anchors.centerIn: parent
                        text: ">"
                        font.family: root.mainFont
                        font.pixelSize: 20
                        font.weight: Font.Bold
                        color: root.onPrimary
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.doLogin()
                    }
                }
            }
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.errorMessage
            visible: root.errorMessage.length > 0
            font.family: root.mainFont
            font.pixelSize: 13
            color: root.criticalColor
        }
    }

    // Upward GNOME-GDM-style session selector popup triggered by Settings Gear.
    Rectangle {
        id: sessionPopup
        visible: root.sessionPopupOpen
        width: 200
        anchors.bottom: bottomRightBar.top
        anchors.bottomMargin: 12
        anchors.right: bottomRightBar.right
        anchors.rightMargin: 44
        radius: 10
        color: Qt.rgba(root.mantleColor.r, root.mantleColor.g, root.mantleColor.b, 0.94)
        border.color: root.overlayColor
        border.width: 1
        implicitHeight: sessionCol.implicitHeight + 16

        Column {
            id: sessionCol
            anchors.fill: parent
            anchors.margins: 8
            spacing: 4

            Repeater {
                model: (typeof sessionModel !== "undefined") ? sessionModel : 0
                delegate: Rectangle {
                    width: sessionCol.width
                    height: 36
                    radius: 7
                    color: index === root.sessionIndex ? root.surfaceAlt : "transparent"

                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        spacing: 10

                        Rectangle {
                            width: 8
                            height: 8
                            radius: 4
                            anchors.verticalCenter: parent.verticalCenter
                            color: index === root.sessionIndex ? root.primaryBright : "transparent"
                        }

                        Text {
                            text: model.name || "Session"
                            font.family: root.mainFont
                            font.pixelSize: 13
                            font.weight: index === root.sessionIndex ? Font.Bold : Font.Normal
                            color: root.textColor
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.sessionIndex = index;
                            root.sessionPopupOpen = false;
                        }
                    }
                }
            }
        }
    }

    // Upward compact power popup triggered by far-right primary power cap.
    Rectangle {
        visible: root.powerPopupOpen
        width: 160
        anchors.bottom: bottomRightBar.top
        anchors.bottomMargin: 12
        anchors.right: bottomRightBar.right
        radius: 10
        color: Qt.rgba(root.mantleColor.r, root.mantleColor.g, root.mantleColor.b, 0.95)
        border.color: root.primaryColor
        border.width: 1
        implicitHeight: powerCol.implicitHeight + 16

        Column {
            id: powerCol
            anchors.fill: parent
            anchors.margins: 8
            spacing: 4

            Repeater {
                model: [
                    { label: "Suspend", act: "suspend" },
                    { label: "Reboot", act: "reboot" },
                    { label: "Shutdown", act: "poweroff" }
                ]
                delegate: Rectangle {
                    width: powerCol.width
                    height: 34
                    radius: 7
                    color: pMa.containsMouse ? root.surfaceAlt : "transparent"

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        text: modelData.label
                        font.family: root.mainFont
                        font.pixelSize: 13
                        color: modelData.act === "poweroff" ? root.criticalColor : root.textColor
                    }

                    MouseArea {
                        id: pMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.powerPopupOpen = false;
                            if (typeof sddm !== "undefined") {
                                if (modelData.act === "suspend") sddm.suspend();
                                else if (modelData.act === "reboot") sddm.reboot();
                                else if (modelData.act === "poweroff") sddm.powerOff();
                            }
                        }
                    }
                }
            }
        }
    }

    // Bottom-left weather / city badge.
    Rectangle {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.leftMargin: 28
        anchors.bottomMargin: 22
        height: 42
        width: weatherText.implicitWidth + 32
        radius: 10
        color: Qt.rgba(root.mantleColor.r, root.mantleColor.g, root.mantleColor.b, 0.88)
        border.color: root.overlayColor
        border.width: 1

        Text {
            id: weatherText
            anchors.centerIn: parent
            text: "󰖔  " + (config.weatherCity || "Ulaanbaatar")
            font.family: root.mainFont
            font.pixelSize: 13
            color: root.textColor
        }
    }

    // Bottom-right status bar with kb-layout, Gear session selector, and slanted power cap.
    Rectangle {
        id: bottomRightBar
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: 28
        anchors.bottomMargin: 22
        height: 42
        width: rightRow.implicitWidth + 12
        radius: 10
        color: Qt.rgba(root.mantleColor.r, root.mantleColor.g, root.mantleColor.b, 0.88)
        border.color: root.overlayColor
        border.width: 1

        Row {
            id: rightRow
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            spacing: 14
            leftPadding: 14

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: {
                    var lay = "en";
                    if (typeof keyboard !== "undefined" && keyboard.layouts && keyboard.layouts.length > 0 &&
                        keyboard.currentLayout >= 0 && keyboard.currentLayout < keyboard.layouts.length) {
                        var item = keyboard.layouts[keyboard.currentLayout];
                        if (item && item.shortName) lay = item.shortName.toLowerCase();
                    }
                    var base = lay.indexOf("mn") >= 0 ? "mn" : "en";
                    return (typeof keyboard !== "undefined" && keyboard.capsLock) ? base.toUpperCase() : base;
                }
                font.family: root.mainFont
                font.pixelSize: 13
                font.weight: Font.Bold
                color: root.textColor

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (typeof keyboard !== "undefined" && keyboard.layouts && keyboard.layouts.length > 1) {
                            keyboard.currentLayout = (keyboard.currentLayout + 1) % keyboard.layouts.length;
                        }
                    }
                }
            }

            Rectangle {
                width: 34
                height: 30
                radius: 7
                anchors.verticalCenter: parent.verticalCenter
                color: root.sessionPopupOpen ? root.surfaceAlt : "transparent"

                Text {
                    anchors.centerIn: parent
                    text: ""
                    font.family: root.mainFont
                    font.pixelSize: 16
                    color: root.textColor
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.powerPopupOpen = false;
                        root.sessionPopupOpen = !root.sessionPopupOpen;
                    }
                }
            }

            Rectangle {
                width: 52
                height: 42
                radius: 9
                color: root.primaryColor

                Text {
                    anchors.centerIn: parent
                    text: "󰐥"
                    font.family: root.mainFont
                    font.pixelSize: 18
                    color: root.onPrimary
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.sessionPopupOpen = false;
                        root.powerPopupOpen = !root.powerPopupOpen;
                    }
                }
            }
        }
    }
}
