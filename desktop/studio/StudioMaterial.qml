import QtQuick

Rectangle {
    id: material
    required property var paletteData
    property bool modalSurface: false
    radius: 26
    color: modalSurface ? paletteData.panel : paletteData.rail
    gradient: paletteData.solid ? null : sheen
    border.width: paletteData.highContrast ? 2 : 1
    border.color: paletteData.solid || modalSurface ? paletteData.line : paletteData.glassEdge

    property Gradient sheen: Gradient {
        GradientStop { position: 0; color: material.modalSurface ? Qt.lighter(material.paletteData.panel, 1.06) : material.paletteData.glassTop }
        GradientStop { position: 1; color: material.modalSurface ? material.paletteData.panel : material.paletteData.glassBottom }
    }
}
