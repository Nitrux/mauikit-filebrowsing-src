/*
 *   Copyright 2018 Camilo Higuita <milo.h@aol.com>
 *
 *   This program is free software; you can redistribute it and/or modify
 *   it under the terms of the GNU Library General Public License as
 *   published by the Free Software Foundation; either version 2, or
 *   (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *   GNU General Public License for more details
 *
 *   You should have received a copy of the GNU Library General Public
 *   License along with this program; if not, write to the
 *   Free Software Foundation, Inc.,
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

import QtQuick
import QtQml

import QtQuick.Controls
import QtQuick.Layouts

import org.mauikit.controls as Maui
import org.mauikit.filebrowsing as FB

import "private" as Private

/**
 * @inherit MauiKit::Controls::Page
 * @brief This control displays the file system entries in a given directory, allows subsequent browsing of the file hierarchy and exposes basic file handling functionality.
 *
 * This controls inherits from MauiKit Page, to checkout its inherited properties refer to the docs.
 * @see MauiKit::Page
 *
 * @image html filebrowser2.png "FileBrowser control"
 *
 * @section features Features
 *
 * This control exposes a series of convenient properties and functions for filtering and sorting, for creating new entries, perform searches, and modify the entries.
 *
 * There are three possible ways to display the contents: Grid, List, and Miller columns, using the `settings.viewType` property.
 * @see FMList::VIEW_TYPE
 *
 * More browsing properties can be tweaked via the exposed `settings` alias property.
 * @see settings
 *
 * Some basic file item actions are implemented by default, like copy, cut, rename and remove, and exposed as methods.
 * @see copy
 * @see cut
 * @see paste
 * @see remove
 *
 * @note This component functionality can be easily expanded to be more feature rich, see for example the Maui Index application.
 *
 * This control allows to perform recursive searches, or simple filtering of elements in the current location by using the search bar. Besides these two, the user can quickly start fly-typing within the browser, to jump quickly to a matching entry.
 *
 * @subsection shorcuts Shortcuts
 * This control supports multiple keyboard shortcuts, for selecting multiple elements, creating new entries, copying, deleting and renaming files.
 *
 * The supported keyboard shortcuts are:
 *
 * - `Ctrl + N` Create a new entry
 * - `Ctrl + F` Open the search bar
 * - `F5`  Refresh/reload the content
 * - `F2` Rename an entry
 * - `Ctrl + A` Select all the entries
 * - `Ctrl + N` Create a new entry
 * - `Ctrl + Shift + ← ↑ → ↓` Select items in any direction
 * - `Ctrl + Return` Open an entry
 * - `Ctrl + V` Paste element in the clipboard to the current location
 * - `Ctrl + X` Cut an entry
 * - `Ctrl + C` Copy an entry
 * - `Ctrl + Delete` Remove an entry
 * - `Ctrl + Backspace` Clear selection/Go back to previous location
 * - `Ctrl + Esc` Clear the selection/Clear the filter
 *
 * @section structure Structure
 *
 * This control inherits from MauiKit Page, so it has a header and footer. The header bar has a search field for performing searches, by default it is hidden.
 *
 * The footer bar by default has contextual buttons, depending on the current location. For example, for the trash location, it has contextual actions for emptying the trash can, etc.
 *
 * @warning It is recommended to not add elements to the footer or header bars, instead - if needed - wrap this control into a MauiKit Page, and utilize its toolbars.
 *
 * @code
 * FB.FileBrowser
 * {
 *    Maui.Controls.showCSD: true
 *    headBar.visible: true
 *    anchors.fill: parent
 *    currentPath: FB.FM.homePath()
 *    settings.viewType: FB.FMList.GRID_VIEW
 * }
 * @endcode
 *
 * <a href="https://invent.kde.org/maui/mauikit-filebrowser/examples/FileBrowser.qml">You can find a more complete example at this link.</a>
 *
 */
Maui.Page
{
    id: control

    onGoBackTriggered: control.goBack()
    onGoForwardTriggered: control.goForward()

    title: view.title

    focus: true

    flickable: control.currentView.flickable

    floatingFooter: false

    showTitle: false

    /**
     * @brief The current URL path for the directory or location.
     * To list a directory path, or other location, use the right schema, some of them are `file://`, `webdav://`, `trash://`/, `tags://`, `fish://`.
     * By default a URL without a well defined schema will be assumed as a local file path.
     *
     * @note KDE KIO is used as the back-end technology, so any of the supported plugins by KIO will also work here.
     *
     * @property string FileBrowser::currentPath
     */
    property alias currentPath : _browser.path
    onCurrentPathChanged : _searchField.clear()

    /**
     * @brief A group of properties for controlling the sorting, listing and other behaviour of the browser.
     * For more details check the BrowserSettings documentation.
     * @see BrowserSettings
     *
     * @code
     * settings.onlyDirs: true
     * settings.sortBy: FB.FMList.LABEL
     * settings.showThumbnails: false
     * @endcode
     *
     * @property BrowserSettings FileBrowser::settings
     */
    readonly property alias settings : _browser.settings

    /**
     * @brief The search field used for queries and current-folder filtering.
     */
    readonly property alias searchField: _searchField

    /**
     * @brief The browser could be in two different view states: [1]the file browsing or [2]the search view.
     * This property gives access to the current view in use.
     */
    readonly property alias view : _stackView.currentItem

    /**
     * @brief An alias to the control listing the entries.
     * This component is handled by BrowserView, and exposed for fine tuning its properties
     * @property BrowserView FileBrowser::browser
     */
    readonly property alias browser : _browser

    /**
     * @brief Optional image source used as fallback artwork for audio files that have no embedded thumbnail.
     * Forwarded to the internal BrowserView. Leave empty to show only the MIME icon.
     * @property string FileBrowser::audioFallbackImageSource
     */
    property alias audioFallbackImageSource: _browser.audioFallbackImageSource

    /**
     *  Optional compact file preview component used by the Miller view.
     */
    property alias millerPreviewComponent: _browser.millerPreviewComponent

    /**
     * @brief Drop area component, for dropping files.
     * By default some of the drop actions are handled, for other type of URIs this alias can be used to handle those.
     *
     * The urlsDropped signal is emitted once one or multiple valid file URLs are dropped, and a popup contextual menu is opened with the supported default actions.
     * @property DropArea FileBrowser::dropArea
     */
    readonly property alias dropArea : _dropArea

    /**
     * @brief Current index of the item selected in the file browser.
     */
    property int currentIndex  : -1

    Binding on currentIndex
    {
        value: currentView.currentIndex
    }

    /**
     *  @brief Current view of the file browser. Possible views are:
     * - List = MauiKit::ListBrowser
     * - Grid = MauiKit::GridBrowser
     * - Miller = the file-aware Miller column view
     * @property Item FileBrowser::currentView
     */
    readonly property QtObject currentView : _stackView.currentItem.browser

    /**
     * @brief The file browser model list.
     * The List and Grid views use the same FMList. The Miller view uses it for the current column and creates its parent and preview models.
     * @see FMList
     */
    readonly property FB.FMList currentFMList : view.currentFMList

    /**
     * @brief The file browser model controller. This is the controller which allows for filtering, index mapping, and sorting.
     * @see MauiModel
     */
    readonly property Maui.BaseModel currentFMModel : view.currentFMModel

    QtObject
    {
        id: _pasteSelection

        property bool pending: false
        property string destination
        property string url
        property var list: null
        property int attempts: 0
        property bool batchMove: false
    }

    Timer
    {
        id: _pasteSelectionTimer
        interval: Maui.Style.units.shortDuration
        repeat: true

        onTriggered:
        {
            if (control.selectPastedFile())
            {
                stop()
            } else if (_pasteSelection.batchMove && _pasteSelection.attempts === 0
                       && _pasteSelection.pending && _pasteSelection.url && control.currentFMList === _pasteSelection.list
                       && String(control.currentPath) === _pasteSelection.destination)
            {
                // Give directory notifications a chance to deliver the last moved file first.
                ++_pasteSelection.attempts
                _pasteSelection.list.refresh()
            } else if (++_pasteSelection.attempts >= 10)
            {
                stop()
                _pasteSelection.pending = false
            }
        }
    }

    Connections
    {
        target: FB.FileOperation

        function onRemovalFinished(urls)
        {
            // Other panes can add to the shared selection while the job runs.
            if (control.selectionBar && control.selectionBar.count)
                control.selectionBar.removeMany(urls)
        }

        function onItemFinished(operation, source, destination)
        {
            if (!_pasteSelection.pending || operation !== "paste" || control.currentFMList !== _pasteSelection.list)
                return

            if (String(FB.FM.parentDir(destination)) !== _pasteSelection.destination)
                return

            _pasteSelection.url = String(destination)
            _pasteSelection.attempts = 0
            if (!_pasteSelection.batchMove)
                control.currentFMList.refresh()
            _pasteSelectionTimer.restart()
        }

        function onFinished(success, errorMessage)
        {
            if (FB.FileOperation.operation !== "paste")
                return

            if (!success)
            {
                _pasteSelection.pending = false
                _pasteSelectionTimer.stop()
            }
        }
    }

    /**
     * @brief Whether the file browser current view is the search view.
     */
    readonly property bool isSearchView : _stackView.currentItem.objectName === "searchView"

    /**
     * @brief Whether the file browser enters selection mode, allowing the selection of multiple items.
     * This will make all the browsing entries checkable.
     * @property bool FileBrowser::selectionMode
     */
    property alias selectionMode: _browser.selectionMode

    /**
     * @brief Size of the items in the grid view.
     * The size is for the combined thumbnail/icon and the title label.
     *
     * @property int FileBrowser::gridItemSize
     */
    property alias gridItemSize : _browser.gridItemSize

    /**
     * @brief Size of the items in the list view.
     * @note The size is actually taken as the size of the icon thumbnail. And it is mapped to the nearest size of the standard icon sizes.
     * @property int FileBrowser::listItemSize
     */
    property alias listItemSize : _browser.listItemSize

    /**
     * @brief The SelectionBar to be used for adding items to the selected group.
     * This is optional, but if it is not set, then some feature will not work, such as selection mode, selection shortcuts etc.
     *
     * @see MauiKit::SelectionBar
     *
     * @code
     * Maui.Page
{
    Maui.Controls.showCSD: true
    anchors.fill: parent
    floatingFooter: true

    FB.FileBrowser
    {
        Maui.Controls.showCSD: true

        anchors.fill: parent
        currentPath: FB.FM.homePath()
        settings.viewType: FB.FMList.GRID_VIEW
        selectionBar: _selectionBar
    }

    footer: Maui.SelectionBar
    {
        id: _selectionBar
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width-(Maui.Style.space.medium*2), implicitWidth)
        maxListHeight: root.height - (Maui.Style.contentMargins*2)

        Action
        {
            icon.name: "love"
        }

        Action
        {
            icon.name: "folder"
        }

        Action
        {
            icon.name: "list-add"
        }

        onExitClicked: clear()
    }
}
     * @endcode
     */
    property Maui.SelectionBar selectionBar : null

    /**
     * @brief Whether the browser is on a read only mode, and modifications are now allowed, such as pasting, moving, removing or renaming.
     * @property bool FileBrowser::readOnly
     */
    property alias readOnly : _browser.readOnly

    /**
     * @brief Whether delete operations should move items to the trash when supported.
     * @property bool FileBrowser::deleteToTrash
     */
    property bool deleteToTrash: true

    /**
     * @brief Emitted when an item has been clicked.
     * @param index the index position of the item
     */
    signal itemClicked(int index)

    /**
     * @brief Emitted when an item has been double clicked.
     * @param index the index position of the item
     */
    signal itemDoubleClicked(int index)

    /**
     *  Emitted when the Miller view requests the preview of a file.
     *  path the file URL to preview
     */
    signal fileRequested(string path)

    property var fileOpenHandler: null
    property var moveHandler: null

    /**
     * @brief Emitted when an item has been right clicked. On mobile devices this is translated from a long press and release.
     * @param index the index position of the item
     */
    signal itemRightClicked(int index)
    signal millerItemRightClicked(var item, var list)

    /**
     * @brief Emitted when an item left emblem badge has been clicked.
     * This is actually a signal to checkable item being toggled.
     * @param index the index position of the item
     */
    signal itemLeftEmblemClicked(int index)


    /**
     * @brief Emitted when an empty area of the browser has been right clicked.
     */
    signal rightClicked()

    /**
     * @brief Emitted when an empty area of the browser has been clicked.
     * @param mouse the object with the event information
     */
    signal areaClicked(var mouse)


    /**
     * @brief A key, physical or not, has been pressed.
     *  @param event the event object contains the relevant information
     */
    signal keyPress(var event)

    /**
     * @brief Emitted when a list of file URLS has been dropped onto the file browser area.
     * @param urls the list of URLs of the files dropped
     */
    signal urlsDropped(var urls)

    headerMargins: Maui.Style.contentMargins
    headBar.visible: control.settings.searchBarVisible
    headBar.leftContent: Loader
    {
        asynchronous: true
        active: control.isSearchView
        visible: active
        sourceComponent: ToolButton
        {
            icon.name: "go-previous"
            display: AbstractButton.IconOnly
            onClicked: control.quitSearch()
        }
    }

    headBar.middleContent: Maui.SearchField
    {
        id: _searchField
        focus: true
        Layout.fillWidth: true
        Layout.maximumWidth: 500
        Layout.alignment: Qt.AlignCenter
        placeholderText: _filterButton.checked ? i18nd("mauikitfilebrowsing", "Filter") : ("Search")
        inputMethodHints: Qt.ImhNoAutoUppercase

        onAccepted:
        {
            if(_filterButton.checked)
            {
                if(text.includes(","))
                {
                    control.view.filters = text.split(",")
                }else
                {
                    control.view.filter = text
                }

            }else
            {
                control.search(text)
            }
        }

        onCleared:
        {
            if(_filterButton.checked)
            {
                control.currentFMModel.clearFilters()
            }
        }

        onTextChanged:
        {
            if(_filterButton.checked)
                _searchField.accepted()
        }

        Keys.enabled: _filterButton.checked
        Keys.onPressed: (event) =>
        {
            // Shortcut for clearing selection
            if(event.key == Qt.Key_Up)
            {
                control.currentView.forceActiveFocus()
            }
        }

        actions: Action
        {
            id: _filterButton
            icon.name: "view-filter"
            //            text: i18nd("mauikitfilebrowsing", "Filter")
            checkable: true
            checked: false
            onTriggered:
            {
                control.view.filter = ""
                _searchField.clear()
                _searchField.forceActiveFocus()
            }
        }
    }

    footBar.visible: control.currentPath.startsWith("trash:/")

    footerPositioning: ListView.InlineFooter

    footBar.leftContent: Button
    {
        visible: control.currentPath.replace(/\/+$/, "") === "trash:"
        readonly property var urls:
        {
            const selection = control.selectionBar && control.selectionBar.count > 0
                ? Array.from(control.selectionBar.uris)
                : (control.currentIndex >= 0 ? [control.currentFMModel.get(control.currentIndex).path] : [])
            return selection.filter(url => /^trash:\/+[^/]+\/?$/.test(String(url)))
        }
        enabled: !control.readOnly && urls.length > 0
        text: i18nd("mauikitfilebrowsing", "Restore")
        icon.name: "edit-undo"
        onClicked: control.currentFMList.restoreFromTrash(urls)
    }

    footBar.rightContent: Button
    {
        visible: control.currentPath.startsWith("trash:/")
        display: AbstractButton.TextOnly
        icon.name: "trash-empty"
        text: i18nd("mauikitfilebrowsing", "Empty Trash")
        onClicked:
        {
            const job = FB.FM.emptyTrash()
            if(job && control.currentFMList)
            {
                job.finished.connect(() => control.currentFMList.clearContents())
            }
        }
    }

    Component
    {
        id: _quitSearchDialogComponent

        Maui.InfoDialog
        {
            id: _quitSearchDialog
            implicitWidth: Maui.Style.units.gridUnit * 22
            template.iconSource: "dialog-warning"
            template.iconSizeHint: 32
            template.iconVisible: true
            padding: 0
            spacing: Maui.Style.space.small
            width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
            height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
            Binding
            {
                target: _quitSearchDialog.contentItem
                property: "rightPadding"
                value: Maui.Style.contentMargins + _quitSearchDialog.contentItem.effectiveScrollBarWidth
            }
            Binding
            {
                target: _quitSearchDialog.footer
                property: "padding"
                value: Maui.Style.contentMargins
            }
            onClosed:
            {
                control.restoreBrowserFocus()
                destroy()
            }
            title: i18n("Cancel Search")
            message: i18n("A file search is still in progress. Do you want to cancel it?")
            Component.onCompleted: standardButton(Dialog.Close).text = i18n("Cancel search")
            onAccepted:
            {
                control.cancelSearch()
            }

            onRejected:
            {
                control.cancelSearch()
                close()
            }
        }
    }

    Connections
    {
        target: control.currentFMList

        function onTrashSizeChecked(urls, tooLarge)
        {
            const dialog = removeDialogComponent.createObject(control, {
                urls: Array.from(urls),
                trash: !tooLarge,
                trashTooLarge: tooLarge
            })
            dialog.open()
        }
    }

    Component
    {
        id: removeDialogComponent

        FB.DeleteDialog
        {
            id: _removeDialog
            trash: control.deleteToTrash

            onConfirmed: (urls) =>
            {
                if (trash)
                    control.currentFMList.moveToTrash(urls)
                else
                    control.currentFMList.removeFiles(urls)
            }

            onClosed:
            {
                control.restoreBrowserFocus()
                destroy()
            }
        }
    }

    Component
    {
        id: newDialogComponent
        //
        Maui.InputDialog
        {
            id: _newDialog
            Binding
            {
                target: _newDialog.footer.contentItem
                property: "layoutDirection"
                value: Qt.RightToLeft
            }
            template.iconSizeHint: 32
            Binding
            {
                target: _newDialog.textEntry.Maui.Controls
                property: "title"
                value: i18nd("mauikitfilebrowsing", "Name")
            }
            Binding
            {
                target: _newDialog.textEntry.Maui.Controls
                property: "subtitle"
                value: _newDialog.createFile
                    ? i18nd("mauikitfilebrowsing", "Name of the new file, including its extension.")
                    : i18nd("mauikitfilebrowsing", "Name of the new folder.")
            }
            Component.onCompleted: standardButton(Dialog.Ok).text = i18nd("mauikitfilebrowsing", "Create")
            padding: 0
            spacing: Maui.Style.space.small
            width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
            height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
            Binding
            {
                target: _newDialog.contentItem
                property: "rightPadding"
                value: Maui.Style.contentMargins + _newDialog.contentItem.effectiveScrollBarWidth
            }
            Binding
            {
                target: _newDialog.footer
                property: "padding"
                value: Maui.Style.contentMargins
            }
            property bool selectionMade: false
            property bool createFile: false

            textEntry.onTextChanged: {
                if (!selectionMade)
                    createFile = textEntry.text.indexOf(".") >= 0
            }

            onClosed:
            {
                control.restoreBrowserFocus()
                destroy()
            }
            title: createFile ? i18nd("mauikitfilebrowsing", "New File") : i18nd("mauikitfilebrowsing", "New Folder")
            message: i18nd("mauikitfilebrowsing", "Create a new folder or a file with a custom name.")

            template.iconSource: createFile ? (FB.FM.getIconName(textEntry.text) || "text-x-generic") : "folder"
            template.iconVisible: true

            onFinished: (text) =>
                        {
                            if (createFile)
                                control.currentFMList.createFile(text)
                            else
                                control.currentFMList.createDir(text)
                        }

            textEntry.icon.source: template.iconSource
            textEntry.placeholderText: createFile
                ? i18nd("mauikitfilebrowsing", "notes.txt")
                : i18nd("mauikitfilebrowsing", "Documents")

            ActionGroup
            {
                id: _newActions
                exclusive: true

                Action
                {
                    id: _newDirOp
                    icon.name: "folder-new"
                    text: i18nd("mauikitfilebrowsing", "Folder")
                    checkable: true
                    checked: !_newDialog.createFile
                    onTriggered: {
                        _newDialog.selectionMade = true
                        _newDialog.createFile = false
                    }
                }

                Action
                {
                    id: _newFileOp
                    icon.name: "document-new"
                    text: i18nd("mauikitfilebrowsing", "File")
                    checkable: true
                    checked: _newDialog.createFile
                    onTriggered: {
                        _newDialog.selectionMade = true
                        _newDialog.createFile = true
                    }
                }
            }

            Maui.SectionItem
            {
                Layout.fillWidth: true
                flat: true
                hoverEnabled: false
                leftPadding: 0
                rightPadding: 0
                label1.text: i18nd("mauikitfilebrowsing", "Item type")
                label2.text: i18nd("mauikitfilebrowsing", "Choose whether to create a folder or a file.")
                label2.wrapMode: Text.Wrap

                ColumnLayout
                {
                    Layout.fillWidth: true
                    spacing: Maui.Style.space.small

                    RadioButton
                    {
                        id: _newDirRadio
                        Layout.fillWidth: true
                        action: _newDirOp
                        icon.width: 16
                        icon.height: 16

                        contentItem: RowLayout
                        {
                            layoutDirection: _newDirRadio.mirrored ? Qt.RightToLeft : Qt.LeftToRight
                            spacing: _newDirRadio.spacing

                            Item
                            {
                                Layout.preferredWidth: _newDirRadio.indicator.width
                            }

                            Maui.ListItemTemplate
                            {
                                Layout.fillWidth: true
                                text1: _newDirRadio.text
                                text2: i18nd("mauikitfilebrowsing", "Create a folder to organize files.")
                                label2.wrapMode: Text.WordWrap
                                iconSource: _newDirRadio.icon.name
                                iconSizeHint: 16
                            }
                        }
                    }

                    RadioButton
                    {
                        id: _newFileRadio
                        Layout.fillWidth: true
                        action: _newFileOp
                        icon.width: 16
                        icon.height: 16

                        contentItem: RowLayout
                        {
                            layoutDirection: _newFileRadio.mirrored ? Qt.RightToLeft : Qt.LeftToRight
                            spacing: _newFileRadio.spacing

                            Item
                            {
                                Layout.preferredWidth: _newFileRadio.indicator.width
                            }

                            Maui.ListItemTemplate
                            {
                                Layout.fillWidth: true
                                text1: _newFileRadio.text
                                text2: i18nd("mauikitfilebrowsing", "Create an empty file.")
                                label2.wrapMode: Text.WordWrap
                                iconSource: _newFileRadio.icon.name
                                iconSizeHint: 16
                            }
                        }
                    }
                }
            }
        }
    }

    Component
    {
        id: renameDialogComponent

        Maui.PopupPage
        {
                id: batchRenameDialog

                property var files: []
                property bool namesValid: false

                widthHint: 0.9
                maxWidth: Maui.Style.units.gridUnit * 30
                maxHeight: Maui.Style.units.gridUnit * 32
                height: Math.min(implicitHeight, maxHeight)
                title: i18np("Rename 1 File", "Rename %1 Files", files.length)
                persistent: false
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                header: Maui.DialogHeader
                {
                    width: parent ? parent.width : implicitWidth
                    title: batchRenameDialog.title
                    onCloseRequested: batchRenameDialog.close()
                }

                actions: [
                    Action
                    {
                        text: i18nd("mauikitfilebrowsing", "Cancel")
                        onTriggered: batchRenameDialog.close()
                    },
                    Action
                    {
                        Maui.Controls.status: Maui.Controls.Positive
                        text: i18nd("mauikitfilebrowsing", "Rename")
                        enabled: batchRenameDialog.namesValid
                        onTriggered: batchRenameDialog.finishRename()
                    }
                ]

                ListModel
                {
                    id: renameModel
                }

                function validName(name)
                {
                    const value = String(name).trim()
                    if (value.length === 0 || value === "." || value === ".."
                            || value.indexOf("/") >= 0 || value.indexOf(String.fromCharCode(92)) >= 0)
                        return false

                    for (let i = 0; i < value.length; ++i)
                    {
                        const code = value.charCodeAt(i)
                        if (code < 32 || code === 127)
                            return false
                    }

                    return true
                }

                function pathForDisplay(path)
                {
                    const value = String(path || "")
                    if (!value.startsWith("file://"))
                        return value

                    try
                    {
                        return decodeURIComponent(value.substring(7))
                    }
                    catch (error)
                    {
                        return value.substring(7)
                    }
                }

                function updateValidity()
                {
                    const names = []
                    for (let i = 0; i < renameModel.count; ++i)
                    {
                        const entry = renameModel.get(i)
                        const name = String(entry.newName).trim()
                        if (!validName(name))
                        {
                            namesValid = false
                            return
                        }

                        const parent = String(FB.FM.parentDir(entry.path))
                        const key = parent + "|" + name
                        if (names.indexOf(key) >= 0)
                        {
                            namesValid = false
                            return
                        }

                        if (name !== entry.originalName)
                        {
                            const separator = parent.endsWith("/") ? "" : "/"
                            if (FB.FM.fileExists(parent + separator + name))
                            {
                                namesValid = false
                                return
                            }
                        }

                        names.push(key)
                    }

                    namesValid = renameModel.count > 0
                }

                function finishRename()
                {
                    if (!namesValid)
                        return

                    for (let i = 0; i < renameModel.count; ++i)
                    {
                        const entry = renameModel.get(i)
                        const name = String(entry.newName).trim()
                        if (name !== entry.originalName)
                            control.currentFMList.renameFile(entry.path, name)
                    }

                    close()
                }

                Component.onCompleted:
                {
                    for (const file of files)
                    {
                        if (file && file.path)
                        {
                            renameModel.append({
                                path: file.path,
                                originalName: String(file.label || ""),
                                newName: String(file.label || ""),
                                icon: file.icon || ""
                            })
                        }
                    }
                    updateValidity()
                }

                onClosed:
                {
                    control.restoreBrowserFocus()
                    destroy()
                }

                stack: Maui.ScrollColumn
                {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 0
                    padding: 0
                    leftPadding: Maui.Style.contentMargins
                    rightPadding: Maui.Style.contentMargins
                    bottomPadding: Maui.Style.space.medium
                    spacing: Maui.Style.space.small

                    Maui.SectionHeader
                    {
                        Layout.fillWidth: true
                        label1.text: i18nd("mauikitfilebrowsing", "Pending files")
                        label2.text: i18np("1 file", "%1 files", renameModel.count)
                    }

                    Repeater
                    {
                        model: renameModel

                        delegate: ColumnLayout
                        {
                            required property int index
                            required property string path
                            required property string originalName
                            required property string newName
                            required property string icon
                            Layout.fillWidth: true
                            spacing: Maui.Style.space.small

                            Maui.ListItemTemplate
                            {
                                Layout.fillWidth: true
                                text1: originalName
                                text2: batchRenameDialog.pathForDisplay(path)
                                iconSource: icon
                                iconSizeHint: Maui.Style.iconSizes.medium
                            }

                            Maui.TextField
                            {
                                Layout.fillWidth: true
                                text: newName
                                placeholderText: i18nd("mauikitfilebrowsing", "New name")
                                onTextChanged:
                                {
                                    if (renameModel.get(index).newName === text)
                                        return

                                    renameModel.setProperty(index, "newName", text)
                                    batchRenameDialog.updateValidity()
                                }
                            }
                        }
                    }
                }
            }
        }

    Component
    {
        id: _newTagDialogComponent
        FB.NewTagDialog
        {
            onClosed:
            {
                control.restoreBrowserFocus()
                destroy()
            }
        }
    }

    /**
     * @private
     */
    property string typingQuery

    Maui.Chip
    {
        z: control.z + 99999
        Maui.Theme.colorSet:Maui.Theme.Complementary
        visible: _typingTimer.running
        label.text: typingQuery
        anchors.left: parent.left
        anchors.top: parent.top
        showCloseButton: false
        anchors.margins: Maui.Style.space.medium
    }

    Timer
    {
        id: _typingTimer
        interval: 250
        onTriggered:
        {
            const index = control.currentFMList.indexOfName(typingQuery)
            if(index > -1)
            {
                control.setCurrentIndex(control.currentFMModel.mappedFromSource(index))
            }

            typingQuery = ""
        }
    }

    Connections
    {
        target: control.currentView
        ignoreUnknownSignals: true

        function onKeyPress(event)
        {
            const index = control.currentIndex
            const item = control.currentFMModel.get(index)

            var pat = /^([a-zA-Z0-9 _-]+)$/

            if(event.count === 1 && event.key !== Qt.Key_Space && pat.test(event.text))
            {
                typingQuery += event.text
                _typingTimer.restart()
                event.accepted = true
            }

            // Shortcuts for refreshing
            if((event.key === Qt.Key_F5))
            {
                control.currentFMList.refresh()
                event.accepted = true
            }

            // Shortcuts for renaming
            if((event.key === Qt.Key_F2))
            {
                control.renameItem()
                event.accepted = true
            }

            // Shortcuts for selecting file
            if((event.key === Qt.Key_A) && (event.modifiers & Qt.ControlModifier))
            {
                control.selectAll()
                event.accepted = true
            }

            if((event.key === Qt.Key_Left || event.key === Qt.Key_Right || event.key === Qt.Key_Down || event.key === Qt.Key_Up) && (event.modifiers & Qt.ControlModifier) && (event.modifiers & Qt.ShiftModifier))
            {
                if(control.selectionBar && control.selectionBar.contains(item.path))
                {
                    control.selectionBar.removeAtUri(item.path)
                }else
                {
                    control.addToSelection(item)
                }
                //event.accepted = true
            }

            //shortcut for opening files
            if(event.key === Qt.Key_Return)
            {
                control.openItem(index)
                event.accepted = true
            }

            // Shortcut for pasting an item
            if((event.key == Qt.Key_V) && (event.modifiers & Qt.ControlModifier))
            {
                control.paste()
                event.accepted = true
            }

            // Shortcut for cutting an item
            if((event.key == Qt.Key_X) && (event.modifiers & Qt.ControlModifier))
            {
                const urls = filterSelection(control.currentPath, item.path)
                control.cut(urls)
                event.accepted = true
            }

            // Shortcut for copying an item
            if((event.key == Qt.Key_C) && (event.modifiers & Qt.ControlModifier))
            {
                const urls = filterSelection(control.currentPath, item.path)
                control.copy(urls)
                event.accepted = true
            }

            // Shortcut for removing an item
            if(event.key === Qt.Key_Delete)
            {
                control.removeSelection(item.path)
                event.accepted = true
            }

            // Shortcut for going back in browsing history
            if(event.key === Qt.Key_Backspace || event.key == Qt.Key_Back)
            {
                if(control.selectionBar && control.selectionBar.count> 0)
                {
                    control.selectionBar.clear()
                }
                else
                {
                    control.goBack()
                }
                event.accepted = true
            }

            // Shortcut for clearing selection and filtering
            if(event.key === Qt.Key_Escape) //TODO not working, the event is not catched or emitted or is being accepted else where?
            {
                if(control.selectionBar && control.selectionBar.count > 0)
                {
                    control.selectionBar.clear()
                }

                control.view.filter = ""
                event.accepted = true
            }

            //Shortcut for opening filtering
            if((event.key === Qt.Key_F) && (event.modifiers & Qt.ControlModifier))
            {
                control.toggleSearchBar()
                event.accepted = true
            }

            control.keyPress(event)
        }

        function onItemsSelected(indexes)
        {
            if(indexes.length)
            {
                control.setCurrentIndex(indexes[0])
                control.selectIndexes(indexes)
            }
        }

        function onItemClicked(index)
        {
            control.setCurrentIndex(index)
            control.itemClicked(index)
            control.currentView.forceActiveFocus()
        }

        function onItemDoubleClicked(index)
        {
            control.setCurrentIndex(index)
            control.itemDoubleClicked(index)
            control.currentView.forceActiveFocus()
        }

        function onFileRequested(path)
        {
            control.fileRequested(path)
            control.currentView.forceActiveFocus()
        }

        function onItemRightClicked(index)
        {
            control.setCurrentIndex(index)
            control.itemRightClicked(index)
            control.currentView.forceActiveFocus()
        }

        function onMillerItemRightClicked(item, list)
        {
            control.millerItemRightClicked(item, list)
            control.currentView.forceActiveFocus()
        }

        function onItemToggled(index, state)
        {
            const item = control.currentFMModel.get(index)

            if(control.selectionBar && control.selectionBar.contains(item.path))
            {
                control.selectionBar.removeAtUri(item.path)
            }else
            {
                control.addToSelection(item)
            }
            control.itemLeftEmblemClicked(index)
            control.currentView.forceActiveFocus()
        }

        function onAreaClicked(mouse)
        {
            if(control.isSearchView)
                return

            if(!Maui.Handy.isMobile && mouse.button === Qt.RightButton)
            {
                control.rightClicked()
            }

            control.areaClicked(mouse)
            control.currentView.forceActiveFocus()
        }
    }

    Maui.ContextualMenu
    {
        id: _dropMenu
        property string urls
        enabled: !control.isSearchView

        MenuItem
        {
            enabled: !control.readOnly
            text: i18nd("mauikitfilebrowsing", "Copy Here")
            icon.name: "edit-copy"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                control.currentFMList.copyInto(urls)
            }
        }

        MenuItem
        {
            enabled: !control.readOnly
            text: i18nd("mauikitfilebrowsing", "Move Here")
            icon.name: "edit-move"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                if (!control.moveHandler || !control.moveHandler(urls, control.currentPath))
                    control.currentFMList.cutInto(urls)
            }
        }

        MenuItem
        {
            enabled: !control.readOnly

            text: i18nd("mauikitfilebrowsing", "Link Here")
            icon.name: "edit-link"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                for(var i in urls)
                    control.currentFMList.createSymlink(urls[i])
            }
        }

        MenuItem
        {
            enabled: FB.FM.isDir(_dropMenu.urls.split(",")[0])
            text: i18nd("mauikitfilebrowsing", "Open Here")
            icon.name: "folder-open"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                control.browser.path = urls[0]
            }
        }

        MenuSeparator {}

        MenuItem
        {
            text: i18nd("mauikitfilebrowsing", "Cancel")
            icon.name: "dialog-cancel"
            onTriggered: _dropMenu.close()
        }
    }

    StackView
    {
        id: _stackView
        anchors.fill: parent
        background: null

        initialItem: DropArea
        {
            id: _dropArea

            readonly property alias browser : _browser
            readonly property alias currentFMList : _browser.currentFMList
            readonly property alias currentFMModel: _browser.currentFMModel
            property alias filter: _browser.filter
            property alias filters: _browser.filters
            readonly property alias title : _browser.title

            onDropped: (drop) =>
                       {
                           if(drop.hasUrls && !Array.from(drop.urls).some(url => FB.FM.isPrivateLocation(url, true)))
                           {
                               _dropMenu.urls = drop.urls.join(",")
                               _dropMenu.show()
                               control.urlsDropped(drop.urls)
                           }
                       }

            opacity:  _dropArea.containsDrag ? 0.5 : 1

            Private.BrowserView
            {
                id: _browser
                anchors.fill: parent
                background: null
                selectionBar: control.selectionBar

                Binding on currentIndex
                {
                    value: control.currentIndex
                    restoreMode: Binding.RestoreBindingOrValue
                }

                Loader
                {
                    active: (control.currentPath === "tags://" ||  control.currentPath === "tags:///") && !control.readOnly
                    visible: active
                    asynchronous: true

                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.rightMargin: Maui.Style.toolBarHeight
                    anchors.bottomMargin: Maui.Style.toolBarHeight + control.flickable.bottomMargin

                    sourceComponent: Maui.FloatingButton
                    {
                        icon.name : "list-add"
                        onClicked:
                        {
                            var dialog = _newTagDialogComponent.createObject(control)
                            dialog.open()
                        }
                    }
                }
            }
        }

        Component
        {
            id: _searchBrowserComponent

            Private.BrowserView
            {
                id: _searchBrowser
                property alias browser : _searchBrowser
                property string searchQuery

                Connections
                {
                    target: FB.FileOperation

                    function onPasteMoveFinished(source)
                    {
                        const rootPath = String(_searchBrowser.currentFMList.path)
                        if (String(source).startsWith(rootPath.endsWith("/") ? rootPath : rootPath + "/"))
                            _refreshSearch.restart()
                    }
                }

                Timer
                {
                    id: _refreshSearch
                    interval: 200
                    onTriggered: _searchBrowser.currentFMList.search(_searchBrowser.searchQuery, true)
                }

                selectionBar: control.selectionBar
                readOnly: true
                path: control.currentPath
                Binding on currentIndex
                {
                    value: control.currentIndex
                    restoreMode: Binding.RestoreBindingOrValue
                }
                background: null

                objectName: "searchView"
                gridItemSize: control.gridItemSize
                listItemSize: control.listItemSize

                currentFMList.autoLoad: false
                settings.viewType: control.settings.viewType
                settings.showThumbnails: control.settings.showThumbnails
                settings.sortBy: control.settings.sortBy
                settings.showHiddenFiles: control.settings.showHiddenFiles
                settings.group: control.settings.group
                settings.foldersFirst: control.settings.foldersFirst
            }
        }
    }

    Component.onCompleted:
    {
        control.currentView.forceActiveFocus()
    }

    /**
     * @brief Copy the given file URLs to the clipboard
     * @param urls the set of URLs to be copied
     **/
    function copy(urls)
    {
        if (Array.from(urls).some(url => FB.FM.isPrivateLocation(url, true)))
            return

        if(urls.length <= 0)
        {
            return
        }

        Maui.Handy.copyToClipboard({"urls": urls}, false)
    }

    /**
     * @brief Add the given URLs to the clipboard and mark them as a cut operation
     * @param urls the set of URLs to cut
     **/
    function cut(urls)
    {
        if (Array.from(urls).some(url => FB.FM.isPrivateLocation(url, true)))
            return

        if(control.readOnly)
            return

        if(urls.length <= 0)
        {
            return
        }

        Maui.Handy.copyToClipboard({"urls": urls}, true)
    }

    /**
     * Paste the contents of the clipboard into the current location, if supported.
     **/
    function paste()
    {

        if (control.readOnly || !control.currentFMList || !control.currentFMList.clipboardHasContent)
            return

        const start = Date.now()
        const clipboard = Maui.Handy.getClipboard()
        const urls = clipboard.urls || []
        if (Array.from(urls).some(url => FB.FM.isPrivateLocation(url, true)))
            return
        if (clipboard.cut && control.moveHandler && control.moveHandler(urls, control.currentPath))
            return
        const trackPaste = urls.length > 0 && !FB.FileOperation.running

        _pasteSelection.batchMove = clipboard.cut === true && urls.length > 1
        _pasteSelection.pending = trackPaste
        _pasteSelection.destination = String(control.currentPath)
        _pasteSelection.url = ""
        _pasteSelection.attempts = 0
        _pasteSelection.list = control.currentFMList

        const beforePaste = Date.now()
        control.currentFMList.paste()
        const beforeClear = Date.now()

        if (trackPaste && !FB.FileOperation.running)
            _pasteSelection.pending = false

        if (control.selectionBar)
            control.selectionBar.clear()

        if (_pasteSelection.batchMove)
            console.info("cut paste browser", "clipboard_setup_ms", beforePaste - start,
                         "paste_call_ms", beforeClear - beforePaste, "selection_clear_ms", Date.now() - beforeClear)
    }

    function selectPastedFile()
    {
        if (!_pasteSelection.pending || !_pasteSelection.url || control.currentFMList !== _pasteSelection.list)
            return false

        const sourceIndex = _pasteSelection.list.indexOfFile(_pasteSelection.url)
        if (sourceIndex < 0)
            return false

        const modelIndex = control.currentFMModel.mappedFromSource(sourceIndex)
        if (modelIndex < 0)
            return false

        control.setCurrentIndex(modelIndex)
        _pasteSelection.pending = false
        return true
    }

    /**
     * Remove the given URLs.Array()this will launch a dialog to confirm this action.
     * @param urls the set of URLs to be removed
     **/
    function remove(urls)
    {
        if(urls.length <= 0)
        {
            return
        }

        const sources = Array.from(urls)
        if (control.deleteToTrash)
        {
            control.currentFMList.checkTrashSize(sources)
            return
        }

        const dialog = removeDialogComponent.createObject(control, { urls: sources, trash: false })
        dialog.open()
    }

    /** Confirm removal of the complete selection, including other directories. */
    function removeSelection(itemPath)
    {
        const urls = selectionBar && selectionBar.count > 0 && selectionBar.contains(itemPath)
            ? Array.from(selectionBar.uris) : [itemPath]
        control.remove(urls)
    }

    /**
     * @brief Given an index position of a element, try to open it, it can be a directory, a file or an executable.
     *
     **/
    function openItem(index)
    {
        const item = control.currentFMModel.get(index)
        const path = item.path

        switch(control.currentFMList.pathType)
        {
        case FB.FMList.CLOUD_PATH: //TODO deprecrated and needs to be removed or clean up for 1.1
            if(item.isdir === "true")
            {
                control.openFolder(path)
            }
            else
            {
                FB.FM.openCloudItem(item)
            }
            break;
        default:
            if(control.selectionMode && item.isdir == "false")
            {
                if(control.selectionBar && control.selectionBar.contains(item.path))
                {
                    control.selectionBar.removeAtPath(item.path)
                }else
                {
                    control.addToSelection(item)
                }
            }
            else
            {
                if(item.isdir == "true")
                {
                    control.openFolder(path)
                }
                else
                {
                    control.openFile(path)
                }
            }
        }
    }

    /**
     * @brief Open a file of the given path URL in the dedicated application
     * @param path The URL of the file
     **/
    function openFile(path)
    {
        if (control.fileOpenHandler)
            control.fileOpenHandler(path)
        else
            FB.FM.openUrl(path)
    }

    /**
     * @brief Open a folder location
     * @param path the URL of the folder location
     * @param transitionDirection the optional Miller column transition direction
     **/
    function openFolder(path, transitionDirection)
    {
        if(!String(path).length)
        {
            return;
        }

        if(control.isSearchView)
        {
            control.quitSearch()
        }

        if(control.settings.viewType === FB.FMList.MILLER_VIEW
                && control.currentView
                && typeof control.currentView.navigateTo === "function")
        {
            control.currentView.navigateTo(path, transitionDirection)
        } else
        {
            control.currentPath = path
        }
        _browser.forceActiveFocus()
    }

    /**
     * @brief Go back to the previous location
     **/
    function goBack()
    {
        control.currentFMList.navigateBack()
    }

    /**
     * @brief Go forward to the location before going back
     **/
    function goForward()
    {
        control.currentFMList.navigateForward()
    }

    /**
     * @brief Go to the location parent directory
     **/
    function goUp()
    {
        openFolder(control.currentFMList.parentPath, -1)
    }

    /**
     * @brief Selects the next item in the view
     */
    function nextItem()
    {
        if(control.settings.viewType === FB.FMList.LIST_VIEW || control.settings.viewType === FB.FMList.MILLER_VIEW)
            _browser.currentView.flickable.incrementCurrentIndex()
        else
            _browser.currentView.flickable.moveCurrentIndexRight()

    }

    /**
     * @brief Selects the previous item in the view
     */
    function previousItem()
    {
        if(control.settings.viewType === FB.FMList.LIST_VIEW || control.settings.viewType === FB.FMList.MILLER_VIEW)
            _browser.currentView.flickable.decrementCurrentIndex()
        else
            _browser.currentView.flickable.moveCurrentIndexLeft()
    }

    function _isSelectable(item)
    {
        return item && typeof item.path === "string"
                && !item.path.startsWith("tags://")
                && !item.path.startsWith("applications://")
    }

    /**
     * @brief Add an item to the selection
     * @param item the item object/map representing the file to be added to the selection
     * @warning For this to work the implementation needs to have passed a `selectionBar`
     * @see selectionBar
     **/
    function addToSelection(item)
    {
        if (control.selectionBar == null || !_isSelectable(item))
        {
            return
        }

        control.selectionBar.append(item.path, item)
    }

    /**
     * @brief Given a list of indexes add them to the selection
     * @param indexes list of index positions
     **/
    function selectIndexes(indexes)
    {
        if(control.selectionBar == null)
        {
            return
        }

        for(var i in indexes)
            addToSelection(control.currentFMModel.get(indexes[i]))
    }

    /**
     * @brief Forces to select all the entries
     *
     * @bug If there are too many entries, this could freeze the UI
     **/
    function selectAll() //TODO for now dont select more than 100 items so things dont freeze or break
    {
        if(control.selectionBar == null)
        {
            return
        }

        const entries = []
        const model = control.currentFMModel
        const source = model.list
        const count = model.count
        for (let i = 0; i < count; ++i)
        {
            const item = source.get(model.mappedToSource(i))
            if (_isSelectable(item))
            {
                item.uri = item.path
                entries.push(item)
            }
        }

        control.selectionBar.appendMany(entries)
    }

    /**
     * @brief Add a bookmark to a given list of paths
     * @param paths a group of directory URLs to be bookmarked
     **/
    function bookmarkFolder(paths) //multiple paths
    {
        for(var i in paths)
        {
            FB.FM.bookmark(paths[i])
        }
    }

    /**
     * @brief Open/close the search bar
     */
    function toggleSearchBar() //only opens the searchbar toolbar, not the search view page
    {
        if(control.settings.searchBarVisible)
        {
            control.settings.searchBarVisible = false
            quitSearch()
            _browser.forceActiveFocus()
        }else
        {
            control.settings.searchBarVisible = true
            _searchField.forceActiveFocus()
        }
    }

    /**
     * @brief Forces to open the search view and start a search.
     **/
    function openSearch() //opens the search view and focuses the search field
    {
        if(!control.isSearchView)
        {
            _stackView.push(_searchBrowserComponent)
        }
        control.settings.searchBarVisible = true
        _searchField.forceActiveFocus()
    }

    /**
     * @brief Forces to close the search view, and return to the browsing view.
     **/
    function cancelSearch()
    {
        control.currentFMList.cancelSearch()
        control.currentFMModel.clearFilters()
        _searchField.clear()
        _filterButton.checked = false
        control.settings.searchBarVisible = false
        if (control.isSearchView)
            _stackView.pop()
        _browser.forceActiveFocus()
    }

    function quitSearch()
    {
        if(control.currentView.loading)
        {
            var dialog = _quitSearchDialogComponent.createObject(control)
            dialog.open()
            return
        }

        control.currentFMModel.clearFilters()
        _searchField.clear()
        _filterButton.checked = false
        control.settings.searchBarVisible = false
        _stackView.pop()
        _browser.forceActiveFocus()
    }

    /**
     * @brief Perform a recursive search starting form the current location and down to all the children directories.
     * @param query the text query to match against
     **/
    function search(query)
    {
        openSearch()
        _filterButton.checked = false
        _searchField.text = query

        _stackView.currentItem.title = i18nd("mauikitfilebrowsing", "Search: %1", query)
        _stackView.currentItem.searchQuery = query
        _stackView.currentItem.currentFMList.search(query, true)

        _stackView.currentItem.forceActiveFocus()
    }

    /**
     * @brief Opens a dialog for typing the name of the new item.
     * The new item can be a file or directory.
     **/
    function newItem()
    {
        if(control.isSearchView)
            return;

        var dialog = newDialogComponent.createObject(control)
        dialog.open()
        dialog.forceActiveFocus()
    }

    /**
     * @brief Opens a dialog for typing the new name of the item
     * This will target the current selected item in the browser view
     **/
    function renameItem(files)
    {
        if(control.isSearchView)
            return;

        var items = files ? files.slice() : []
        if(!files && control.selectionBar && control.selectionBar.count > 0)
        {
            for(var uri of control.selectionBar.uris)
            {
                const item = FB.FM.getFileInfo(uri)
                if(item && item.path)
                    items.push(item)
            }
        }

        if(items.length === 0)
            items.push(control.currentFMModel.get(control.currentIndex))

        var dialog = renameDialogComponent.createObject(control, ({"files": items}))
        dialog.open()
        dialog.forceActiveFocus()
    }

    /**
     * @brief Opens a dialog to confirm this operation
     * This will target the current selected item in the browser view
     **/
    function removeItem()
    {
        if(control.isSearchView)
            return;

        var dialog = renameDialogComponent.createObject(control)
        dialog.open()
        dialog.forceActiveFocus()
    }

    /**
     * @brief Filters the contents of the selection to the current path.
     * @note Keep in mind that the selection bar can have entries from multiple different locations. With this method only the entries which are inside the `currentPath` will be returned.
     *
     * @param currentPath The currentPath must be a directory, so the selection entries can be compared as its parent directory.
     * @param itemPath The itemPath is a default item path in case the selectionBar is empty
     *
     * @return the list of entries in the selection that match the currentPath as their parent directory
     **/
    function filterSelection(currentPath, itemPath)
    {
        var res = []

        if(selectionBar && selectionBar.count > 0 && selectionBar.contains(itemPath))
        {
            const uris = selectionBar.uris
            for(var uri of uris)
            {
                if(String(FB.FM.parentDir(uri)) === currentPath)
                {
                    res.push(uri)
                }
            }

        } else
        {
            res = [itemPath]
        }

        return res
    }

    /**
     *  Sets the index on the active visual browser view.
     */
    function setCurrentIndex(index)
    {
        if (control.currentView)
            control.currentView.setCurrentIndex(index)
    }

    /**
     *  Restores focus to the current view after a popup has closed.
     */
    function restoreBrowserFocus()
    {
        Qt.callLater(() => control.forceActiveFocus())
    }

    /**
     *  Forces focus to the current view.
     */
    function forceActiveFocus()
    {
        if(control.currentView)
            control.currentView.forceActiveFocus()
    }
}
