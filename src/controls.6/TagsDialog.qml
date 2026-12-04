import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import org.mauikit.controls as Maui
import org.mauikit.filebrowsing as FB

/**
 * @inherit org::mauikit::controls::PopupPage
 * @brief A popup dialog for selecting between all the available tags to associate to a given set of file URLs.
 *
 * This popup page also allows to create new tags, rename them and remove existing ones.
 *
 * To associate the set of file URLs, use the exposed property `composerList.urls`, which is an alias to TagsList::urls.
 * @see composerList
 * @see TagsList::urls
 * The `composerList` property exposes most of the available properties for tweaking the behaviour, and also contains the methods to perform any modifications to the tags.
 *
 * @image html tagsdialog.png "Example using the TagsDialog control"
 *
 * @code
 * Maui.Page
 * {
 *    Maui.Controls.showCSD: true
 *    anchors.fill: parent
 *
 *    title: "Add tags to a file"
 *
 *    FB.FileBrowser
 *    {
 *        id: _fileBrowser
 *        anchors.fill: parent
 *        currentPath: StandardPaths.writableLocation(StandardPaths.DownloadLocation)
 *        settings.viewType: FB.FMList.LIST_VIEW
 *        onItemClicked: (index) =>
 *                        {
 *                            _tagsDialog.composerList.urls = [_fileBrowser.currentFMModel.get(index).url]
 *                            _tagsDialog.open()
 *                        }
 *    }
 *
 *    FB.TagsDialog
 *    {
 *        id: _tagsDialog
 *        composerList.strict: false //Show all the associated tags to the file
 *        onTagsReady: (tags) => console.log(tags)
 *    }
 * }
 * @endcode
 */
Maui.PopupPage
{
    id: control

    title: i18nd("mauikitfilebrowsing", "Tags")

    header: Maui.DialogHeader
    {
        width: parent ? parent.width : implicitWidth
        title: control.title
        onCloseRequested: control.close()
    }

    /**
     * @brief An alias to the TagsList list/model controlling and listing all of the available tags.
     * @see TagsListmodel
     * @property TagsList TagsDialog::tagList
     */
    readonly property alias taglist : _tagsList

    /**
     * @brief An alias to the Mauikit ListBrowser element listing the tag elements.
     * @property MauiKit::ListBrowser TagsDialog::listView
     */
    readonly property alias listView: _listView

    /**
     * @brief An alias to the TagsList controller and model.
     * This property is exposed to set the file URLs to which perform any new assignment or removal of tags.
     * Refer to its documentation for more details on the available actions.
     * @property TagsList TagsDialog::composerList
     */
    readonly property alias composerList: tagListComposer.list

    /**
     * @brief Emitted once the current set of tags has been saved to the target file URLs.
     * This can include removals or additions depending on how the composer list was edited.
     * @param tags the list of tag names that was saved
     */
    signal tagsReady(var tags)

    property string thumbnailSource

    hint: 1

    maxHeight: Math.min(implicitHeight, Maui.Style.units.gridUnit * 30)
    maxWidth: Maui.Style.units.gridUnit * 22

    actions: [

        Action
        {
            Maui.Controls.status: Maui.Controls.Positive
            text: i18nd("mauikitfilebrowsing", "Save")
            onTriggered: control.setTags()
        },

        Action
        {
            text: i18nd("mauikitfilebrowsing", "Cancel")
            onTriggered: control.close()
        }
    ]
    headBar.visible: false
    Maui.InfoDialog
    {
        id: _deleteDialog
        implicitWidth: Maui.Style.units.gridUnit * 22
        Binding
        {
            target: _deleteDialog.footer.contentItem
            property: "layoutDirection"
            value: Qt.RightToLeft
        }
        template.iconSizeHint: 32
        template.iconVisible: true
        padding: 0
        spacing: Maui.Style.space.small
        width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
        height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
        Binding
        {
            target: _deleteDialog.contentItem
            property: "rightPadding"
            value: Maui.Style.contentMargins + _deleteDialog.contentItem.effectiveScrollBarWidth
        }
        Binding
        {
            target: _deleteDialog.footer
            property: "padding"
            value: Maui.Style.contentMargins
        }

        property string tag
        title: i18nd("mauikitfilebrowsing", "Delete %1", tag)
        message: i18nd("mauikitfilebrowsing", "Are you sure you want to delete this tag? This action can not be undone.")
        template.iconSource: "tag"
        standardButtons: Dialog.Discard | Dialog.Cancel
        Component.onCompleted: standardButton(Dialog.Discard).text = i18nd("mauikitfilebrowsing", "Delete")
        onDiscarded:
        {
            FB.Tagging.removeTag(tag)
            _deleteDialog.close()
        }

        onRejected: _deleteDialog.close()
    }

    Maui.PopupPage
    {
        id: _editDialog
        property string originalTag: ""
        property string errorMessage: ""

        title: i18nd("mauikitfilebrowsing", "Edit Tag")
        maxWidth: Maui.Style.units.gridUnit * 22
        persistent: true
        spacing: Maui.Style.space.small

        function openForTag(tag)
        {
            originalTag = tag
            errorMessage = ""
            open()
        }

        function saveTag()
        {
            if (!_saveTagAction.enabled)
                return

            if (FB.Tagging.renameTag(originalTag, _editNameField.text))
                close()
            else
                errorMessage = i18nd("mauikitfilebrowsing", "Could not rename the tag. The name may already be in use.")
        }

        onAboutToShow: _editNameField.text = originalTag
        onOpened:
        {
            _editNameField.forceActiveFocus()
            _editNameField.selectAll()
        }

        Maui.ListItemTemplate
        {
            Layout.fillWidth: true
            iconSource: "edit-rename"
            iconSizeHint: 32
            iconVisible: true
            label2.text: i18nd("mauikitfilebrowsing", "Enter a new name for the tag.")
            label2.wrapMode: Text.WordWrap
        }

        Maui.TextField
        {
            id: _editNameField
            Layout.fillWidth: true
            Maui.Controls.title: i18nd("mauikitfilebrowsing", "Name")
            Maui.Controls.subtitle: _editDialog.errorMessage.length > 0 ? _editDialog.errorMessage
                : i18nd("mauikitfilebrowsing", "Changes the name wherever this tag is used. Spaces and line breaks are not allowed.")
            Maui.Controls.status: _editDialog.errorMessage.length > 0 ? Maui.Controls.Negative : Maui.Controls.Normal
            icon.source: "tag"
            placeholderText: i18nd("mauikitfilebrowsing", "e.g. Photos")
            validator: RegularExpressionValidator { regularExpression: /[^ \n]+/ }
            onTextEdited: _editDialog.errorMessage = ""
            onAccepted: _editDialog.saveTag()
        }

        actions: [
            Action
            {
                text: i18nd("mauikitfilebrowsing", "Cancel")
                onTriggered: _editDialog.close()
            },
            Action
            {
                id: _saveTagAction
                text: i18nd("mauikitfilebrowsing", "Save")
                Maui.Controls.status: Maui.Controls.Positive
                enabled: _editNameField.acceptableInput
                    && _editNameField.text.trim().length > 0
                    && _editNameField.text.trim() !== _editDialog.originalTag
                onTriggered: _editDialog.saveTag()
            }
        ]
    }

    stack: [

        ColumnLayout
        {
            Layout.fillWidth: true
            spacing: Maui.Style.space.small

            Maui.SectionHeader
            {
                readonly property var firstItemInfo: composerList.urls.length > 0
                                                      ? FB.FM.getFileInfo(composerList.urls[0])
                                                      : ({})
                Layout.fillWidth: true
                label1.text: firstItemInfo.label || i18nd("mauikitfilebrowsing", "Selected files")
                label2.text: i18np("1 file", "%1 files", composerList.urls.length)
            }

            Maui.TextField
            {
                id: tagText
                Layout.fillWidth: true
                Layout.leftMargin: Maui.Style.space.small
                Layout.rightMargin: Maui.Style.space.small
                placeholderText: i18nd("mauikitfilebrowsing", "Filter or add a new tag")
                icon.source: "tag"
                onAccepted: control.commitPendingTags()
                onTextChanged: _tagsModel.filter = text
            }

            FB.TagList
            {
                id: tagListComposer
                Layout.fillWidth: true
                visible: count > 0
                onTagRemoved: (index) => list.remove(index)
                placeholderText: i18nd("mauikitfilebrowsing", "No tags yet.")
            }
        },

        Rectangle
        {
            Layout.fillHeight: true
            Layout.fillWidth: true
            implicitHeight: _listView.implicitHeight + Maui.Style.contentMargins * 2
            color: Maui.Theme.alternateBackgroundColor
            radius: Maui.Style.radiusV
            border.color: Maui.Theme.backgroundColor

            Maui.ListBrowser
            {
                id: _listView
                anchors.fill: parent
                anchors.margins: Maui.Style.contentMargins
                padding: 0
                spacing: Maui.Style.space.small
                clip: true
                currentIndex: -1

                holder.emoji: "tag"
                holder.visible: _listView.count === 0
                holder.title: i18nd("mauikitfilebrowsing", "No Tags!")
                holder.body: i18nd("mauikitfilebrowsing", "Create new tags to organize your files.")

                model: Maui.BaseModel
                {
                    id: _tagsModel
                    sort: "tag"
                    sortOrder: Qt.AscendingOrder
                    recursiveFilteringEnabled: true
                    sortCaseSensitivity: Qt.CaseInsensitive
                    filterCaseSensitivity: Qt.CaseInsensitive
                    list: FB.TagsListModel
                    {
                        id: _tagsList
                        strict: false
                    }
                }

                delegate: Maui.SectionItem
                {
                    id: _tagRow
                    readonly property string tagName: model.tag
                    width: ListView.view.width
                    flat: true
                    label1.text: tagName
                    label1.elide: Text.ElideRight
                    label1.wrapMode: Text.NoWrap
                    iconSource: model.icon
                    iconSizeHint: Maui.Style.iconSizes.small

                    template.content: Row
                    {
                        spacing: Maui.Style.space.tiny

                        Rectangle
                        {
                            anchors.verticalCenter: parent.verticalCenter
                            color: model.color ? model.color : "transparent"
                            height: Maui.Style.iconSizes.small
                            radius: height / 2
                            width: height
                        }

                        ToolButton
                        {
                            text: i18nd("mauikitfilebrowsing", "Edit")
                            icon.name: "document-edit"
                            icon.color: pressed || down || checked || highlighted || hovered
                                        ? Maui.ColorUtils.contrastingTextColor(background.color)
                                        : _tagRow.template.foregroundColor
                            display: AbstractButton.IconOnly
                            ToolTip.visible: hovered
                            ToolTip.text: text
                            onClicked: _editDialog.openForTag(_tagRow.tagName)
                        }

                        ToolButton
                        {
                            text: i18nd("mauikitfilebrowsing", "Delete")
                            icon.name: "edit-delete"
                            icon.color: pressed || down || checked || highlighted || hovered
                                        ? Maui.ColorUtils.contrastingTextColor(background.color)
                                        : _tagRow.template.foregroundColor
                            display: AbstractButton.IconOnly
                            ToolTip.visible: hovered
                            ToolTip.text: text
                            onClicked:
                            {
                                _deleteDialog.tag = _tagRow.tagName
                                _deleteDialog.open()
                            }
                        }
                    }

                    onClicked:
                    {
                        _listView.currentIndex = index
                        control.appendSelectedTag()
                    }
                }
            }
        }
    ]

    onClosed:
    {
        composerList.urls = []
        tagText.clear()
        _tagsModel.filter = ""
    }

    onOpened: tagText.forceActiveFocus()

    /**
     * @brief Saves the currently composed set of tags to the target file URLs,
     * emits the `tagsReady` signal and then closes the dialog.
     */
    function setTags()
    {
        commitPendingTags()
        const tags = tagListComposer.list.tags
        composerList.updateToUrls(tags)
        control.tagsReady(tags)
        close()
    }

    function appendSelectedTag()
    {
        const tagItem = _tagsModel.get(_listView.currentIndex)

        if (tagItem)
            tagListComposer.list.appendItem(tagItem)
    }

    function commitPendingTags()
    {
        const pendingText = tagText.text.trim()

        if (pendingText.length === 0)
            return

        const tags = pendingText.split(",")
        for (var i in tags)
        {
            const myTag = tags[i].trim()

            if (myTag.length === 0)
                continue

            _tagsList.append(myTag)
            tagListComposer.list.append(myTag)
        }

        tagText.clear()
    }
}
