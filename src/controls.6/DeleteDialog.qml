import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import org.mauikit.controls as Maui
import org.mauikit.filebrowsing as FB

/**
 * Confirms deletion or moving files to Trash. The caller performs the operation
 * in onConfirmed, using the complete URL list captured when the dialog opens.
 */
Maui.InfoDialog
{
    id: control

    property var urls: []
    property bool trash: false
    property bool trashTooLarge: false

    signal confirmed(var urls)

    readonly property string itemName:
    {
        if (!urls || urls.length !== 1 || !String(urls[0]).length)
            return ""

        const info = FB.FM.getFileInfo(urls[0])
        if (info && info.label)
            return info.label

        const name = String(urls[0]).replace(/\/+$/, "").split("/").pop()
        try
        {
            return decodeURIComponent(name)
        }
        catch (error)
        {
            return name
        }
    }

    implicitWidth: Maui.Style.units.gridUnit * 22
    width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
    height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
    padding: 0
    spacing: Maui.Style.space.small

    title: trash ? i18nd("mauikitfilebrowsing", "Move to Trash") : i18nd("mauikitfilebrowsing", "Delete")
    message:
    {
        if (trashTooLarge)
        {
            if (urls.length === 1)
                return i18nd("mauikitfilebrowsing", "“%1” is too large for Trash. Do you want to permanently delete it instead? This action cannot be undone.", itemName)
            return i18nd("mauikitfilebrowsing", "One or more selected items are too large for Trash. Do you want to permanently delete all %1 selected items instead? This action cannot be undone.", urls.length)
        }

        if (trash)
        {
            if (itemName.length)
                return i18nd("mauikitfilebrowsing", "Are you sure you want to move “%1” to Trash?", itemName)
            return urls.length > 1
                ? i18nd("mauikitfilebrowsing", "Are you sure you want to move these %1 files to Trash?", urls.length)
                : i18nd("mauikitfilebrowsing", "Are you sure you want to move this file to Trash?")
        }

        if (itemName.length)
            return i18nd("mauikitfilebrowsing", "Are you sure you want to delete “%1”? This action cannot be undone.", itemName)
        return urls.length > 1
            ? i18nd("mauikitfilebrowsing", "Are you sure you want to delete these %1 files? This action cannot be undone.", urls.length)
            : i18nd("mauikitfilebrowsing", "Are you sure you want to delete this file? This action cannot be undone.")
    }

    template.iconSource: "user-trash"
    template.iconSizeHint: 32
    template.iconVisible: true
    template.label2.textFormat: Text.PlainText
    template.label2.wrapMode: Text.Wrap
    template.label2.elide: Text.ElideNone

    Binding
    {
        target: control.template.leftLabels.Layout
        property: "minimumWidth"
        value: 0
    }
    Binding
    {
        target: control.template.label2.Layout
        property: "minimumWidth"
        value: 0
    }
    Binding
    {
        target: control.contentItem
        property: "rightPadding"
        value: Maui.Style.contentMargins + control.contentItem.effectiveScrollBarWidth
    }
    Binding
    {
        target: control.footer
        property: "padding"
        value: Maui.Style.contentMargins
    }
    Binding
    {
        target: control.footer.contentItem
        property: "layoutDirection"
        value: Qt.RightToLeft
    }

    standardButtons: Dialog.Discard | Dialog.Cancel
    Component.onCompleted: standardButton(Dialog.Discard).text = Qt.binding(() => control.trash
        ? i18nd("mauikitfilebrowsing", "Trash") : i18nd("mauikitfilebrowsing", "Delete"))

    onAboutToShow: urls = Array.from(urls)
    onDiscarded:
    {
        confirmed(urls)
        close()
    }
    onRejected: close()
}
