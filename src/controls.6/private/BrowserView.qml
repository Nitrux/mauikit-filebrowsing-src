import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import org.mauikit.controls as Maui
import org.mauikit.filebrowsing as FB

/**
 * @inherit org::mauikit::controls::AltBrowser
 * @brief The browsing view implementation for the FileBrowser control.
 *
 * @warning This control is private and only exposed for tweaking its properties. It can not be instantiated manually.
 *
 */
Maui.AltBrowser
{
    id: control

    headBar.visible: false

    customView: _millerView

    title: currentFMList.pathName

    enableLassoSelection: true

    gridView.itemSize : control.gridItemSize
    gridView.itemHeight: gridView.cellWidth
    gridView.flickable.reuseItems: false

    background: null
    /**
     * @brief It is possible to insert an arbitrary element for each entry. The component here declared will be drawn on top of the entry delegate in the grid view, and on the far right side in the list view.
     * The entry element model details are accessible via the `model` property. For example `model.name`, `model.url`, etc.
     */
    property Component delegateInjector : null
    property Maui.SelectionBar selectionBar: null

    /**
     * @brief An alias to the current popup dialog being shown.
     * @property Item BrowserView::dialog
     */
    readonly property alias dialog :_dialogLoader.item
    Loader
    {
        id: _dialogLoader
    }

    QtObject
    {
        id: _private
        property string displayedPath
        readonly property var parentPositions: new Map()
        property var pendingPosition: null
        property int gridIconSize: Maui.Style.mapToIconSizes(control.gridItemSize)
        property int listIconSize:  Maui.Style.mapToIconSizes(control.listItemSize)
    }

    Binding on currentIndex
    {
        when: control.currentView
        value: control.currentView.currentIndex
    }

    viewType: settings.viewType === FB.FMList.ICON_VIEW ? Maui.AltBrowser.ViewType.Grid : (settings.viewType === FB.FMList.MILLER_VIEW && objectName !== "searchView" ? Maui.AltBrowser.ViewType.Custom : Maui.AltBrowser.ViewType.List)

    onPathChanged:
    {
        _private.displayedPath = control.path
        if (!_private.pendingPosition)
            control.setCurrentIndex(0)
        control.currentView.forceActiveFocus()
    }

    // Initial batches are unsorted. Only show the parent at its restored position.
    Binding
    {
        target: control.flickable
        property: "opacity"
        when: _private.pendingPosition !== null && control.loading
        value: 0
    }

    model: Maui.BaseModel
    {
        id: _browserModel
        list: FB.FMList
        {
            id: _commonFMList
            active: control.visible || !autoLoad
            path: control.path

            onStatusChanged:
            {
                // LOADING precedes pathChanged, while the outgoing rows are still visible.
                if (status.code === FB.PathStatus.LOADING)
                {
                    _private.pendingPosition = null
                    const previous = _private.displayedPath
                    if (!previous || !autoLoad || control.viewType === Maui.AltBrowser.ViewType.Custom)
                        return

                    const saved = _private.parentPositions.get(previous)
                    if (saved && saved.parent === path)
                    {
                        _private.pendingPosition = saved
                        _private.parentPositions.delete(previous)
                    }
                    else if (path.startsWith(previous.endsWith("/") ? previous : previous + "/"))
                    {
                        const view = control.flickable
                        _private.parentPositions.set(path, {
                            parent: previous, child: path, type: control.viewType,
                            offset: view.contentY - view.originY
                        })
                    }
                }
                else if (status.code === FB.PathStatus.READY && _private.pendingPosition)
                {
                    const saved = _private.pendingPosition
                    _private.pendingPosition = null
                    if (path !== saved.parent || control.viewType !== saved.type)
                        return
                    const sourceIndex = _commonFMList.indexOfFile(saved.child)
                    const index = sourceIndex < 0 ? -1 : _browserModel.mappedFromSource(sourceIndex)
                    if (index < 0)
                        return
                    const view = control.flickable
                    view.forceLayout()
                    control.setCurrentIndex(index)
                    view.contentY = view.originY + saved.offset
                    view.positionViewAtIndex(index, ListView.Visible)
                }
            }
            // If user is already inside a hidden local path (for example ~/.config),
            // force hidden listing so the directory content is not unintentionally empty.
            readonly property bool _forceHiddenForCurrentPath: {
                const currentPath = control.path ? control.path.toString() : ""
                return currentPath.startsWith("file://") && /\/\.[^/]+(\/|$)/.test(currentPath)
            }
            onSortByChanged: if(settings.group) groupBy()
            onlyDirs: settings.onlyDirs
            filterType: settings.filterType
            filters: settings.filters
            sortBy: settings.sortBy
            hidden: settings.showHiddenFiles || _forceHiddenForCurrentPath
            foldersFirst: settings.foldersFirst
        }

        recursiveFilteringEnabled: true
        sortCaseSensitivity: Qt.CaseInsensitive
        filterCaseSensitivity: Qt.CaseInsensitive
    }

    Keys.enabled: true

    MillerView
    {
        id: _millerView
        anchors.fill: parent
        visible: control.viewType === Maui.AltBrowser.ViewType.Custom
        enabled: visible
        currentFMList: _commonFMList
        currentFMModel: _browserModel
        currentPath: control.path
        selectionMode: control.selectionMode
        selectionBar: control.selectionBar
        showThumbnails: settings.showThumbnails
        showHiddenFiles: settings.showHiddenFiles
        foldersFirst: settings.foldersFirst
        sortBy: _commonFMList.sortBy
        listItemSize: control.listItemSize
        audioFallbackImageSource: control.audioFallbackImageSource
        previewComponent: control.millerPreviewComponent

        onItemClicked: (index) => control.itemClicked(index)
        onItemDoubleClicked: (index) => control.itemDoubleClicked(index)
        onItemRightClicked: (index) => control.itemRightClicked(index)
        onItemContextMenuRequested: (item, list) => control.millerItemRightClicked(item, list)
        onItemToggled: (index, state) => control.itemToggled(index, state)
        onKeyPress: (event) => control.keyPress(event)
        onFolderRequested: (path) => control.path = path
        onFileRequested: (path) => control.fileRequested(path)
        onContentDropped: (drop, target) =>
        {
            if (Array.from(drop.urls).some(url => FB.FM.isPrivateLocation(url, true)))
                return
            _dropMenu.urls = drop.urls.join(",")
            _dropMenu.target = target
            _dropMenu.show()
        }
    }
    Keys.onPressed: (event) =>
    {
        control.keyPress(event)
        event.accepted = false
    }

    /**
     * @brief The current location path.
     * @see FMList::path
     * @property string BrowserView::path
     */
    property alias path : _commonFMList.path

    /**
     * @brief The size of the items in the grid. This is the total sum of the thumbnail icon and the name label.
     * The icon size is calculated to match always a standard icon size.
     * By default this is set to `140`
     */
    property int gridItemSize : 140

    /**
     * @brief The height size of the list elements.
     * By default this is set to `Style.rowHeight`
     */
    property int listItemSize : Maui.Style.rowHeight

    /**
     * @brief Optional image source used when an audio file has no embedded artwork thumbnail.
     * Leave empty to keep the default icon-only fallback.
     */
    property string audioFallbackImageSource: ""

    /**
     * @brief An alias to access the grouped setting preferences for tweaking the file listing properties.
     * @see BrowserSettings
     * @property BrowserSettings BrowserView::settings
     */
    /**
     *  Optional compact file preview component used by the Miller view.
     */
    property Component millerPreviewComponent: null

    readonly property alias settings : _settings

    /**
     * @brief Whether the listing of the location contents is still loading. This can be false if the contents are ready or have failed, to check those other conditions refer to the FMList::status property.
     * @see FMList::status::code
     */
    readonly property bool loading : currentFMList.status.code === FB.PathStatus.LOADING
    readonly property bool searchLoadingPlaceholder: loading && objectName === "searchView"

    /**
     * @see FMList::readOnly
     * @property bool BrowserView::readOnly
     */
    property alias readOnly: _commonFMList.readOnly

    /**
     * @brief An alias to the FMList model list and controller for listing the location contents and exposing the browsing management action methods.
     * @note The sorting of the location contents is done via this object properties, and not using the MauiKit MauiModel wrapper.
     * @see currentFMModel
     *
     * @property FMList BrowserView::currentFMList
     */
    readonly property alias currentFMList : _commonFMList

    /**
     * @brief An alias to the MauiKit MauiModel, wrapping the currentFMList.
     * @property MauiKit::MauiModel BrowserView::currentFMModel
     */
    readonly property alias currentFMModel : _browserModel

    /**
     * @brief The string value to filter the location contents.
     * @see MauiKit::MauiModel::filter BrowserView::filter
     */
    property alias filter : _browserModel.filter

    /**
     * @brief The list of strings values to filter the location contents.
     * @see MauiKit::MauiModel::filter BrowserView::filters
     */
    property alias filters: _browserModel.filters

    /**
     * @brief Emitted when an entry item has been clicked.
     * @param index the index position of the item
     * @note To correctly map and index position to the actual item entry in the model use the `currentFMModel.get()` method, this will take care of correctly mapping the indexes in case the content has been filtered or sorted.
     */
    signal itemClicked(int index)

    /**
     * @brief Emitted when an entry has been double clicked.
     * @param index the index position of the item
     */
    signal itemDoubleClicked(int index)

    /**
     *  Emitted when the Miller view requests the preview of a file.
     *  path the file URL to preview
     */
    signal fileRequested(string path)

    /**
     * @brief Emitted when an entry has been right clicked.
     * @param index the index position of the item
     */
    signal itemRightClicked(int index)
    signal millerItemRightClicked(var item, var list)

    /**
     * @brief Emitted when an entry selection has been toggled.
     * @param index the index position of the item
     * @param state the checked state
     */
    signal itemToggled(int index, bool state)

    /**
     * @brief Emitted when a set of entries has been selected by using the lasso selection.
     * @param indexes the list of indexes positions selected
     */
    signal itemsSelected(var indexes)

    /**
     * @brief Emitted when a keyboard key has been pressed
     * @param event the object with the event information
     */
    signal keyPress(var event)

    /**
     * @brief Emitted when the background area has been clicked
     * @param mouse the object with the event information
     */
    signal areaClicked(var mouse)

    /**
     * @brief Emitted when the background area has been right clicked. This can be consumed for launching a contextual menu.
     * @param mouse the object with the event information
     */
    signal areaRightClicked(var mouse)

    Connections
    {
        target: control.currentView
        ignoreUnknownSignals: true

        function onItemsSelected(indexes)
        {
            control.itemsSelected(indexes)
        }

        function onAreaClicked(mouse)
        {
            control.currentView.forceActiveFocus()
            control.areaClicked(mouse)
        }

        function onAreaRightClicked(mouse)
        {
            control.currentView.forceActiveFocus()
            control.areaRightClicked(mouse)
        }
    }

    BrowserSettings
    {
        id: _settings
        onGroupChanged:
        {
            if(settings.group)
            {
                groupBy()
            }
            else
            {
                currentView.section.property = ""
            }
        }
    }

    BrowserHolder
    {
        id: _holder
        browser: _commonFMList
    }

    Maui.ProgressIndicator
    {
        id: _scanningProgress
        width: parent.width
        anchors.bottom: parent.bottom
        visible: control.loading && control.objectName === "searchView"
    }

    holder.visible: searchLoadingPlaceholder || _holder.visible
    holder.emoji: searchLoadingPlaceholder ? "edit-find" : _holder.emoji
    holder.title: searchLoadingPlaceholder ? i18nd("mauikitfilebrowsing", "Searching files…") : _holder.title
    holder.body: searchLoadingPlaceholder
        ? i18nd("mauikitfilebrowsing", "Scanning this location for matches. Results will appear here as they are found.")
        : _holder.body

    Maui.ContextualMenu
    {
        id: _dropMenu
        property string urls
        property url target
        readonly property bool targetIsDirectory: FB.FM.isDir(target)
        readonly property bool canMerge: !targetIsDirectory && !control.readOnly && !FB.FM.isPrivateLocation(target, true)
        readonly property bool canTransfer: targetIsDirectory && !control.readOnly

        MenuItem
        {
            Component
            {
                id: _mergeDialogComponent

                Maui.InputDialog
                {
                    id: _mergeDialog
                    Binding
                    {
                        target: _mergeDialog.textEntry.Maui.Controls
                        property: "subtitle"
                        value: i18nd("mauikitfilebrowsing", "Name of the folder that will contain the selected files.")
                    }
                    textEntry.icon.source: template.iconSource
                    Binding
                    {
                        target: _mergeDialog.footer.contentItem
                        property: "layoutDirection"
                        value: Qt.RightToLeft
                    }
                    template.iconSource: "folder"
                    template.iconSizeHint: 32
                    template.iconVisible: true
                    Binding
                    {
                        target: _mergeDialog.textEntry.Maui.Controls
                        property: "title"
                        value: i18nd("mauikitfilebrowsing", "Directory name")
                    }
                    Component.onCompleted: standardButton(Dialog.Ok).text = i18nd("mauikitfilebrowsing", "Merge")
                    padding: 0
                    spacing: Maui.Style.space.small
                    width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
                    height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
                    Binding
                    {
                        target: _mergeDialog.contentItem
                        property: "rightPadding"
                        value: Maui.Style.contentMargins + _mergeDialog.contentItem.effectiveScrollBarWidth
                    }
                    Binding
                    {
                        target: _mergeDialog.footer
                        property: "padding"
                        value: Maui.Style.contentMargins
                    }
                    property var urls

                    readonly property string directoryName: textEntry.text.trim()
                    readonly property bool hasName: directoryName.length > 0
                    readonly property bool dirExists: hasName && FB.FM.fileExists(control.path + "/" + directoryName)
                    readonly property bool hasValidName: hasName && !dirExists

                    function updateValidation()
                    {
                        const acceptButton = standardButton(Dialog.Ok)
                        if (acceptButton)
                            acceptButton.enabled = hasValidName

                        if (!hasName)
                        {
                            alert("", 0)
                        }
                        else if (dirExists)
                        {
                            alert(i18nd("mauikitfilebrowsing", "Directory already exists."), 2)
                        }
                        else
                        {
                            alert(i18nd("mauikitfilebrowsing", "Looks good."), 0)
                        }
                    }

                    onDirectoryNameChanged: updateValidation()
                    onOpened: updateValidation()

                    title: i18nd("mauikitfilebrowsing", "Merge %1 Files", urls.length)
                    message:i18nd("mauikitfilebrowsing", "Give a name to the new directory where all files will be merge.")

                    textEntry.placeholderText: i18nd("mauikitfilebrowsing", "Merged files")

                    onFinished:
                    {
                        FB.FM.group(_mergeDialog.urls, control.path, directoryName)
                    }
                }
            }

            visible: _dropMenu.canMerge
            height: visible ? implicitHeight : -_dropMenu.spacing
            text: i18nd("mauikitfilebrowsing", "Merge Here")
            icon.name: "edit-group"
            onTriggered:
            {
                var urls = _dropMenu.urls.split(",")
                urls.push(_dropMenu.target)
                _dialogLoader.sourceComponent = _mergeDialogComponent
                dialog.urls = urls
                dialog.open()
            }
        }

        MenuItem
        {
            visible: _dropMenu.canTransfer
            height: visible ? implicitHeight : -_dropMenu.spacing
            text: i18nd("mauikitfilebrowsing", "Copy Here")
            icon.name: "edit-copy"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                FB.FM.copy(urls, _dropMenu.target)
            }
        }

        MenuItem
        {
            visible: _dropMenu.canTransfer
            height: visible ? implicitHeight : -_dropMenu.spacing
            text: i18nd("mauikitfilebrowsing", "Move Here")
            icon.name: "edit-move"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                FB.FM.cut(urls, _dropMenu.target)
            }
        }

        MenuItem
        {
            visible: _dropMenu.canTransfer
            height: visible ? implicitHeight : -_dropMenu.spacing
            text: i18nd("mauikitfilebrowsing", "Link Here")
            icon.name: "edit-link"
            onTriggered:
            {
                const urls = _dropMenu.urls.split(",")
                for(var i in urls)
                    FB.FM.createSymlink(urls[i], _dropMenu.target)
            }
        }

    }

    listView.section.delegate: Maui.LabelDelegate
    {
        id: delegate
        width: ListView.view.width
        height: Maui.Style.toolBarHeightAlt
        text: control.listView.section.property == "date" || control.listView.section.property === "modified" ?  Qt.formatDateTime(new Date(section), "d MMM yyyy") : section
        isSection: true
    }

    function mimeFallbackIcon(mimeValue)
    {
        const mime = String(mimeValue || "")

        if (mime === "inode/directory")
            return "folder"
        if (mime.startsWith("audio/"))
            return "audio-x-generic"
        if (mime.startsWith("video/"))
            return "video-x-generic"
        if (mime.startsWith("image/"))
            return "image-x-generic"
        if (mime.startsWith("text/"))
            return "text-x-generic"

        if (mime.length > 0)
            return mime.replace("/", "-")

        return "application-octet-stream"
    }

    function thumbnailSourceForEntry(mimeValue, thumbnailValue, sizeValue, item, view)
    {
        if (!settings.showThumbnails)
            return ""

        const mime = String(mimeValue || "")
        const thumb = String(thumbnailValue || "")

        const parsedSize = parseInt(String(sizeValue || "0"), 10)
        const isZeroSizedFile = !isNaN(parsedSize) && parsedSize === 0

        if (isZeroSizedFile)
            return ""

        if (thumb.length === 0)
        {
            if (mime.startsWith("audio/") && control.audioFallbackImageSource.length > 0)
                return control.audioFallbackImageSource

            return ""
        }

        if (view && item.y + item.height > view.contentY && item.y < view.contentY + view.height
                && thumb.startsWith("image://thumbnailer/item?"))
            return thumb.replace("image://thumbnailer/", "image://thumbnailer/priority/")

        return thumb
    }

    function effectiveAudioThumbnailSource(mimeValue, sourceValue, imageStatus, paintedWidth, paintedHeight)
    {
        const mime = String(mimeValue || "")
        const source = String(sourceValue || "")

        if (!mime.startsWith("audio/") || control.audioFallbackImageSource.length === 0)
            return source

        if (source.length === 0)
            return control.audioFallbackImageSource

        const fromThumbnailer = source.startsWith("image://thumbnailer/")
        const failed = (imageStatus === Image.Error)
            || (imageStatus === Image.Ready && paintedWidth <= 0 && paintedHeight <= 0)

        if (fromThumbnailer && failed)
            return control.audioFallbackImageSource

        return source
    }

    listDelegate: Maui.ListBrowserDelegate
    {
        id: delegate
        readonly property string path : model.path
        readonly property string folderCountRevision: path + "|" + String(model.modified || "") + "|" + String(model.count || "")
        onFolderCountRevisionChanged: if (model.isdir === true || model.isdir === "true") control.currentFMList.requestFolderCount(path)

        function pathForDisplay(path)
        {
            const value = String(path || "")
            if (!value.startsWith("file:///"))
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
        readonly property string resolvedIconSource: (() =>
                                                     {
                                                         const icon = String(model.icon || "")
                                                         if (icon.length > 0)
                                                             return icon

                                                         const mime = String(model.mime || "")
                                                         return control.mimeFallbackIcon(mime)
                                                     })()

        width: ListView.view.width

        iconSource: rawImageSource.length > 0 && !thumbnailFailed ? "" : resolvedIconSource

        label1.text: model.label ? model.label : ""
        label2.text: control.objectName === "searchView" ? delegate.pathForDisplay(model.path) : ""
        label3.text : model.mime ? (model.mime === "inode/directory" ? (model.count ? model.count + i18nd("mauikitfilebrowsing", " items") : "") : Maui.Handy.formatSize(model.size)) : ""
        label4.text: model.modified ? Maui.Handy.formatDate(model.modified, "MM/dd/yyyy") : ""
        iconSizeHint: _private.listIconSize

        tooltipText: control.objectName === "searchView" ? delegate.pathForDisplay(model.path) : model.path

        contentItem.z: checked ? 1 : 0
        checkable: control.selectionMode || checked
        readonly property string rawImageSource: height > 32 ? control.thumbnailSourceForEntry(model.mime, model.thumbnail, model.size, delegate, ListView.view) : ""
        readonly property bool thumbnailFailed: template.iconItem
                                                && template.iconItem.image.status === Image.Error
        imageSource: control.visible ? control.effectiveAudioThumbnailSource(model.mime, rawImageSource, _audioArtworkProbe.status, _audioArtworkProbe.paintedWidth, _audioArtworkProbe.paintedHeight) : ""

        template.imageColorize: control.audioFallbackImageSource.length > 0
                                && String(delegate.imageSource) === String(control.audioFallbackImageSource)
        template.imageColorizationColor: Maui.ColorUtils.tintWithAlpha(delegate.effectiveForegroundColor, Maui.Theme.highlightColor, 0.2)
        template.imageBrightness: Maui.ColorUtils.grayForColor(template.imageColorizationColor)
                                  - Maui.ColorUtils.grayForColor("#4d4d4d")

        checked: selectionBar ? selectionBar.contains(model.path) : false
        template.iconContainer.opacity: model.hidden == "true" ? 0.5 : 1
        draggable: !FB.FM.isPrivateLocation(model.path, true)
                   && (!selectionBar || selectionBar.dragEnabled || !selectionBar.contains(model.path))

        Image
        {
            id: _audioArtworkProbe
            visible: false
            asynchronous: true
            cache: false
            source: control.visible && settings.showThumbnails && String(model.mime || "").startsWith("audio/")
                    && delegate.rawImageSource.startsWith("image://thumbnailer/")
                    ? delegate.rawImageSource : ""
            sourceSize.width: 256
            sourceSize.height: 256
        }

        Drag.keys: ["text/uri-list"]
        Drag.mimeData: delegate.draggable && (delegate.mouseArea.pressed || delegate.Drag.active) ? {
            "text/uri-list": filterSelection(control.path, model.path)
        } : {}

        Item
        {
            Layout.fillHeight: true
            Layout.preferredWidth: height
            visible: (model.issymlink == true) || (model.issymlink == "true")

            Maui.Icon
            {
                source: "link"
                height: Maui.Style.iconSizes.small
                width: Maui.Style.iconSizes.small
                anchors.centerIn: parent
                color: label1.color
            }
        }

        Loader
        {
            id: _injectorLoader
            asynchronous: true
            property var itemData : model
            sourceComponent: control.delegateInjector
            Layout.fillHeight: true
            Layout.preferredWidth: visible ? height : 0
            active: control.delegateInjector
            visible: active

            function syncItemData()
            {
                if (item && typeof item.itemData !== "undefined")
                    item.itemData = itemData
            }

            onItemDataChanged: syncItemData()
            onLoaded: syncItemData()
        }

        onClicked: function(mouse)
        {
            const anchorIndex = control.currentIndex
            control.setCurrentIndex(index)

            if ((mouse.button == Qt.LeftButton) && (mouse.modifiers & Qt.ControlModifier))
            {
                control.itemsSelected([index])
            } else if ((mouse.button == Qt.LeftButton) && (mouse.modifiers & Qt.ShiftModifier))
            {
                // var lastSelectedIndex = findLastSelectedIndex(control.listView.flickable, control.listView.count)

                // if(lastSelectedIndex < 0)
                // {
                //     return
                // }
                control.itemsSelected(control.range(anchorIndex, index))

            } else if (mouse.button == Qt.LeftButton && control.selectionMode && model.isdir !== "true")
            {
                control.itemsSelected([index])
            } else
            {
                control.itemClicked(index)
            }
        }

        onDoubleClicked:
        {
            control.setCurrentIndex(index)
            control.itemDoubleClicked(index)
        }

        onPressAndHold:
        {
            if(!Maui.Handy.isTouch)
                return

            control.setCurrentIndex(index)
            control.itemRightClicked(index)
        }

        onRightClicked:
        {
            control.setCurrentIndex(index)
            control.itemRightClicked(index)
        }

        onToggled: function(state)
        {
            control.setCurrentIndex(index)
            control.itemToggled(index, state)
        }

        onContentDropped: function(drop)
        {
            if (Array.from(drop.urls).some(url => FB.FM.isPrivateLocation(url, true)))
                return
            _dropMenu.urls = drop.urls.join(",")
            _dropMenu.target = model.path
            _dropMenu.show()
        }

        ListView.onRemove:
        {
            if(selectionBar)
            {
                selectionBar.removeAtUri(delegate.path)
            }
        }

        Connections
        {
            target: selectionBar

            function onUriRemoved(uri)
            {
                if (uri !== model.path)
                    return

                delegate.checked = Qt.binding(function() { return selectionBar ? selectionBar.contains(model.path) : false })
            }

            function onUriAdded(uri)
            {
                if (uri !== model.path)
                    return

                delegate.checked = Qt.binding(function() { return selectionBar ? selectionBar.contains(model.path) : false })
            }

            function onCleared()
            {
                delegate.checked = Qt.binding(function() { return selectionBar ? selectionBar.contains(model.path) : false })
            }
        }
    }

    gridDelegate: Item
    {
        height: GridView.view.cellHeight
        width: GridView.view.cellWidth
        readonly property alias checked : delegate.checked

        GridView.onRemove:
        {
            if(selectionBar)
            {
                selectionBar.removeAtUri(delegate.path)
            }
        }

        Maui.GridBrowserDelegate
        {
            id: delegate
            readonly property string path : model.path
            readonly property string folderCountRevision: path + "|" + String(model.modified || "") + "|" + String(model.count || "")
            onFolderCountRevisionChanged: if (model.isdir === true || model.isdir === "true") control.currentFMList.requestFolderCount(path)
            readonly property string resolvedIconSource: (() =>
                                                         {
                                                             const icon = String(model.icon || "")
                                                             if (icon.length > 0)
                                                                 return icon

                                                             const mime = String(model.mime || "")
                                                             return control.mimeFallbackIcon(mime)
                                                         })()

            template.imageWidth: control.gridView.itemSize
            template.imageHeight: control.gridView.itemSize

            anchors.fill: parent
            anchors.margins: Maui.Handy.isMobile ? Maui.Style.space.tiny : Maui.Style.space.medium

            template.labelSizeHint: 42
            iconSizeHint: _private.gridIconSize
            readonly property string rawImageSource: control.thumbnailSourceForEntry(model.mime, model.thumbnail, model.size, parent, parent.GridView.view)
            readonly property bool thumbnailFailed: template.iconItem
                                                    && template.iconItem.image.status === Image.Error
            imageSource: control.visible ? control.effectiveAudioThumbnailSource(model.mime, rawImageSource, _audioArtworkProbe.status, _audioArtworkProbe.paintedWidth, _audioArtworkProbe.paintedHeight) : ""

            template.imageColorize: control.audioFallbackImageSource.length > 0
                                    && String(delegate.imageSource) === String(control.audioFallbackImageSource)
            template.imageColorizationColor: Maui.ColorUtils.tintWithAlpha(delegate.effectiveForegroundColor, Maui.Theme.highlightColor, 0.2)
            template.imageBrightness: Maui.ColorUtils.grayForColor(template.imageColorizationColor)
                                      - Maui.ColorUtils.grayForColor("#4d4d4d")

            template.fillMode: Image.PreserveAspectFit
            template.maskRadius: 0
            iconSource: rawImageSource.length > 0 && !thumbnailFailed ? "" : resolvedIconSource
            label1.text: model.label
            label1.wrapMode: Text.NoWrap
            label2.font.pointSize: Maui.Style.fontSizes.tiny
            label2.text: model.mime ? (model.mime === "inode/directory" ? (model.count ? model.count + i18nd("mauikitfilebrowsing", " items") : "") : Maui.Handy.formatSize(model.size)) : ""

            isCurrentItem: parent.GridView.isCurrentItem || checked
            tooltipText: model.label
            contentItem.z: checked ? 1 : 0
            checkable: control.selectionMode || checked
            checked: (selectionBar ? selectionBar.contains(model.path) : false)
            draggable: !FB.FM.isPrivateLocation(model.path, true)
                       && (!selectionBar || selectionBar.dragEnabled || !selectionBar.contains(model.path))
            template.iconContainer.opacity: model.hidden == "true" ? 0.5 : 1

            Image
            {
                id: _audioArtworkProbe
                visible: false
                asynchronous: true
                cache: false
                source: control.visible && settings.showThumbnails && String(model.mime || "").startsWith("audio/")
                        && delegate.rawImageSource.startsWith("image://thumbnailer/")
                        ? delegate.rawImageSource : ""
                sourceSize.width: 256
                sourceSize.height: 256
            }

            Drag.keys: ["text/uri-list"]
            Drag.mimeData: delegate.draggable && (delegate.mouseArea.pressed || delegate.Drag.active) ? {
                "text/uri-list": filterSelection(control.path, model.path)
            } : {}

            Maui.Icon
            {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Maui.Style.space.medium

                visible: (model.issymlink == true) || (model.issymlink == "true")

                source: "link"
                color: Maui.Theme.textColor
                height: Maui.Style.iconSizes.small
            }

            Loader
            {
                id: _injectorLoader
                asynchronous: true
                property var itemData : model
                sourceComponent: control.delegateInjector
                anchors.fill: parent
                active: control.delegateInjector

                function syncItemData()
                {
                    if (item && typeof item.itemData !== "undefined")
                        item.itemData = itemData
                }

                onItemDataChanged: syncItemData()
                onLoaded: syncItemData()
            }

            onClicked: function(mouse)
            {
                const anchorIndex = control.currentIndex
                control.setCurrentIndex(index)

                if ((mouse.button == Qt.LeftButton) && (mouse.modifiers & Qt.ControlModifier))
                {
                    control.itemsSelected([index])
                } else if ((mouse.button == Qt.LeftButton) && (mouse.modifiers & Qt.ShiftModifier))
                {
                    // var lastSelectedIndex = findLastSelectedIndex(control.gridView.flickable, index)

                    // if(lastSelectedIndex < 0)
                    // {
                    //     return
                    // }
                    // control.itemsSelected(control.range(lastSelectedIndex, index))
                    control.itemsSelected(control.range(anchorIndex, index))
                } else if (mouse.button == Qt.LeftButton && control.selectionMode && model.isdir !== "true")
                {
                    control.itemsSelected([index])
                } else
                {
                    control.itemClicked(index)
                }
            }

            onDoubleClicked:
            {
                control.setCurrentIndex(index)
                control.itemDoubleClicked(index)
            }

            onPressAndHold:
            {
                if(!Maui.Handy.isTouch)
                    return

                control.setCurrentIndex(index)
                control.itemRightClicked(index)
            }

            onRightClicked:
            {
                control.setCurrentIndex(index)
                control.itemRightClicked(index)
            }

            onToggled: function(state)
            {
                control.setCurrentIndex(index)

                control.itemToggled(index, state)
            }

            onContentDropped: function(drop)
            {
                if (Array.from(drop.urls).some(url => FB.FM.isPrivateLocation(url, true)))
                    return
                _dropMenu.urls = drop.urls.join(",")
                _dropMenu.target = model.path
                _dropMenu.show()
            }

            Connections
            {
                target: selectionBar

                function onUriRemoved(uri)
                {
                    if (uri !== model.path)
                        return

                    delegate.checked = Qt.binding(function() { return selectionBar ? selectionBar.contains(model.path) : false })
                }

                function onUriAdded(uri)
                {
                    if (uri !== model.path)
                        return

                    delegate.checked = Qt.binding(function() { return selectionBar ? selectionBar.contains(model.path) : false })
                }

                function onCleared()
                {
                    delegate.checked = Qt.binding(function() { return selectionBar ? selectionBar.contains(model.path) : false })
                }
            }
        }
    }

    /**
     * @brief Forces the view to re-organize the content entries into subgroups, that will depend on the current sorting key o group the entries by name, size, or date, etc.
     * @note When this is invoked the view will go into the list mode - grouping is not supported in the grid view mode.
     */
    function groupBy()
    {
        var prop = ""
        var criteria = ViewSection.FullString

        switch(control.currentFMList.sortBy)
        {
        case FB.FMList.LABEL:
            prop = "label"
            criteria = ViewSection.FirstCharacter
            break;
        case FB.FMList.MIME:
            prop = "mime"
            break;
        case FB.FMList.SIZE:
            prop = "size"
            break;
        case FB.FMList.DATE:
            prop = "date"
            break;
        case FB.FMList.MODIFIED:
            prop = "modified"
            break;
        }

        if(!prop)
        {
            control.currentView.section.property = ""
            return
        }

        control.settings.viewType = FB.FMList.LIST_VIEW
        control.currentView.section.property = prop
        control.currentView.section.criteria = criteria
    }

    /**
     * @private
     */
    function findLastSelectedIndex(view, limit)
    {
        var res = -1;
        for(var i = 0; i < limit; i++)
        {
            if(view.itemAtIndex(i).checked)
            {
                res = i
            }
        }

        return res;
    }

    /**
     * @private
     */
    function range(start, end)
    {
        const isReverse = (start > end);
        const targetLength = isReverse ? (start - end) + 1 : (end - start ) + 1;
        const arr = new Array(targetLength);
        const b = Array.apply(null, arr);
        const result = b.map((discard, n) => {
                                 return (isReverse) ? n + end : n + start;
                             });

        return (isReverse) ? result.reverse() : result;
    }

    /**
     * @brief Sets the index on the active visual browser view.
     */
    function setCurrentIndex(index)
    {
        if (control.currentView)
            control.currentView.currentIndex = index
    }

    /**
     *  Forces focus to the current browsing view.
     */
    function forceActiveFocus()
    {
        control.currentView.forceActiveFocus()
    }
}
