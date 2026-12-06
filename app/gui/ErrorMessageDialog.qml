import QtQuick
import QtQuick.Controls

import SystemProperties 1.0

NavigableMessageDialog {
    standardButtons: Dialog.Ok | (SystemProperties.hasBrowser ? Dialog.Help : 0)
    imageSrc: "qrc:/res/baseline-error_outline-24px.svg"
}
