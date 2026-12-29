import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import org.mauikit.controls as Maui
import org.mauikit.filebrowsing as FB

/**
 * Displays all active file operations and the operations waiting behind them.
 *
 * The active section remains fixed while the waiting and failed operations are
 * independently scrollable. The popup is non-modal and can be dismissed while
 * operations continue in the background.
 */
Maui.PopupPage
{
    id: control

    property Item anchorItem: null
    property int anchorMargin: Maui.Style.space.medium
    property bool positionUpdatePending: false
    property int dialogItemThreshold: 2
    property int dialogSizeThreshold: 1024 * 1024
    property int dialogOpenDelay: Maui.Style.units.longDuration * 2
    property string lastSummaryText: ""
    property bool replaceConflicts: false
    property var operationSnapshot: ({ activeIds: [], waitingIds: [], failedIds: [], conflict: {} })
    readonly property int failedOperationCount: operationSnapshot.failedIds.length
    readonly property real operationScrollBarWidth: Math.max(activeOperationsScroll.scrollView.ScrollBar.vertical.width,
                                                           waitingOperationsScroll.scrollView.ScrollBar.vertical.width) + Maui.Style.space.small

    Component.onCompleted: synchronizeOperationModels(FB.FileOperation.operationSnapshot())

    anchors.centerIn: undefined
    widthHint: 0.9
    maxWidth: Maui.Style.units.gridUnit * 30
    maxHeight: parent ? Math.max(0, parent.height - anchorMargin * 2) : implicitHeight
    height: Math.min(implicitHeight, maxHeight)
    modal: false
    persistent: true
    closePolicy: Popup.CloseOnReleaseOutside | (conflictDialog.canCancelPaste ? Popup.NoAutoClose : Popup.CloseOnEscape)

    enter: Transition
    {
        NumberAnimation
        {
            property: "opacity"
            from: 0
            to: 1
            duration: Maui.Style.units.shortDuration
            easing.type: Easing.OutCubic
        }
    }

    exit: Transition
    {
        NumberAnimation
        {
            property: "opacity"
            from: 1
            to: 0
            duration: Maui.Style.units.shortDuration
            easing.type: Easing.InCubic
        }
    }

    headBar.visible: false
    closeButtonVisible: false
    scrollView.rightPadding: scrollView.leftPadding

    function synchronizeOperationModel(model, previous, ids)
    {
        let first = 0
        while (first < previous.length && first < ids.length && previous[first] === ids[first])
            ++first

        // Most updates remove a completed transfer and leave the rest of the queue intact.
        let oldEnd = previous.length
        let newEnd = ids.length
        while (oldEnd > first && newEnd > first && previous[oldEnd - 1] === ids[newEnd - 1])
        {
            --oldEnd
            --newEnd
        }

        if (oldEnd > first)
            model.remove(first, oldEnd - first)
        for (let i = first; i < newEnd; ++i)
            model.insert(i, { operationId: ids[i] })
    }

    function synchronizeOperationModels(snapshot)
    {
        synchronizeOperationModel(activeModel, operationSnapshot.activeIds, snapshot.activeIds)
        synchronizeOperationModel(waitingModel, operationSnapshot.waitingIds, snapshot.waitingIds)
        // Refresh delegate details only after removing rows that have finished.
        operationSnapshot = snapshot
    }

    function conflictItemName(path)
    {
        const original = String(path || "")
        const value = original.endsWith("/") ? original.slice(0, -1) : original
        const separator = value.lastIndexOf("/")
        return separator >= 0 ? value.slice(separator + 1) : value
    }

    function finishConflictRename(dialog)
    {
        const start = Date.now()
        if (dialog.submittedName.length > 0)
            FB.FileOperation.renameConflict(dialog.operationId, dialog.submittedName)
        const end = Date.now()
        console.info("conflict rename", dialog.operationId, dialog.submittedName.length ? "submitted" : "dismissed",
                     "close_dispatch_ms", start - conflictDialog.responseStart, "rename_call_ms", end - start)
        dialog.submittedName = ""
        conflictDialog.renaming = false
        // The closing operation window retains its rows until its exit transition ends.
        synchronizeConflictDialog(FB.FileOperation.operationSnapshot())
    }

    function synchronizeConflictDialog(snapshot)
    {
        if (conflictDialog.renaming)
            return

        const conflict = snapshot.conflict
        if (!conflict.conflictPending)
        {
            conflictDialog.responseStart = 0
            conflictDialog.operationId = -1
            if (conflictDialog.visible)
            {
                conflictDialog.closeHandled = true
                conflictDialog.close()
            }
            return
        }

        const canRename = (conflict.kind === "copy" || conflict.kind === "move") && conflict.itemCount === 1
        conflictDialog.batchPaste = conflict.batchPaste
        conflictDialog.operationId = conflict.id
        conflictDialog.conflictDestination = conflict.conflictDestination
        conflictDialog.conflictKind = conflict.operation === "rename" ? "move" : conflict.kind
        conflictDialog.canRename = canRename
        if (!control.visible)
            control.open()
        if (!conflictDialog.visible)
        {
            conflictDialog.promptStart = Date.now()
            conflictDialog.open()
        }
    }

    function schedulePosition()
    {
        if (!control.visible || control.positionUpdatePending || FB.FileOperation.operationCount === 0)
            return

        control.positionUpdatePending = true
        Qt.callLater(function()
        {
            control.positionUpdatePending = false
            if (control.visible && FB.FileOperation.operationCount > 0)
                control.positionNextToAnchor()
        })
    }

    function positionNextToAnchor()
    {
        if (!control.parent)
            return

        const margin = control.anchorMargin
        if (!control.anchorItem || !control.anchorItem.visible
                || control.anchorItem.width <= 0 || control.anchorItem.height <= 0)
        {
            control.x = Math.max(margin, (control.parent.width - control.width) / 2)
            control.y = Math.max(margin, (control.parent.height - control.height) / 2)
            return
        }

        const anchorPosition = control.anchorItem.mapToItem(control.parent, 0, 0)
        const centeredX = anchorPosition.x + (control.anchorItem.width - control.width) / 2
        const belowY = anchorPosition.y + control.anchorItem.height + margin
        const aboveY = anchorPosition.y - control.height - margin

        control.x = Math.max(margin, Math.min(control.parent.width - control.width - margin, centeredX))
        const targetY = belowY + control.height <= control.parent.height - margin ? belowY : aboveY
        control.y = Math.max(margin, Math.min(control.parent.height - control.height - margin, targetY))
    }

    function dialogShouldOpenImmediately()
    {
        return control.failedOperationCount > 0
                || control.operationSnapshot.maxItems > control.dialogItemThreshold
                || control.operationSnapshot.maxBytes > control.dialogSizeThreshold
    }

    function scheduleDialogOpen()
    {
        if (control.visible || FB.FileOperation.operationCount === 0)
            return

        if (control.dialogShouldOpenImmediately())
        {
            dialogOpenTimer.stop()
            control.open()
            return
        }

        if (!dialogOpenTimer.running)
            dialogOpenTimer.start()
    }

    function delegateOperation(id)
    {
        // A pooled delegate can outlive its operation until the view reuses it.
        const item = FB.FileOperation.operationById(id)
        if (item.id !== undefined)
            return item

        return { active: false, pauseSupported: false, canCancel: false, canClear: false,
                 progress: 0, totalBytes: 0 }
    }

    function operationTitle(item)
    {
        const source = item.sourceName || ""
        const count = item.itemCount
        const operation = item.operation

        if (item.kind === "external")
            return operation

        if (item.status === "failed")
            return source.length > 0 && count === 1
                    ? i18nd("mauikitfilebrowsing", "Failed: %1", source)
                    : i18np("Failed: %1 item", "Failed: %1 items", count)

        if (item.status === "queued")
            return source.length > 0 && count === 1
                    ? i18nd("mauikitfilebrowsing", "Waiting: “%1”", source)
                    : i18np("Waiting: %1 item", "Waiting: %1 items", count)

        if (source.length > 0 && count === 1)
        {
            if (operation === "copy")
                return i18nd("mauikitfilebrowsing", "Copying “%1”", source)
            if (operation === "paste")
                return i18nd("mauikitfilebrowsing", "Pasting: “%1”", source)
            if (operation === "move")
                return i18nd("mauikitfilebrowsing", "Moving “%1”", source)
            if (operation === "rename")
                return i18nd("mauikitfilebrowsing", "Renaming “%1”", source)
            if (operation === "delete")
                return i18nd("mauikitfilebrowsing", "Deleting “%1”", source)
            if (operation === "restore")
                return i18nd("mauikitfilebrowsing", "Restoring “%1”", source)
            if (operation === "trash")
                return i18nd("mauikitfilebrowsing", "Moving %1 to Trash", source)
        }

        if (operation === "copy")
            return i18np("Copying %1 item", "Copying %1 items", count)
        if (operation === "paste")
            return i18np("Pasting %1 item", "Pasting %1 items", count)
        if (operation === "move")
            return i18np("Moving %1 item", "Moving %1 items", count)
        if (operation === "rename")
            return i18np("Renaming %1 item", "Renaming %1 items", count)
        if (operation === "delete")
            return i18np("Deleting %1 item", "Deleting %1 items", count)
        if (operation === "restore")
            return i18np("Restoring %1 item", "Restoring %1 items", count)
        if (operation === "trash")
            return i18np("Moving %1 item to Trash", "Moving %1 items to Trash", count)
        return i18nd("mauikitfilebrowsing", "Working")
    }

    function operationStatus(item)
    {
        if (item.status === "paused")
            return i18nd("mauikitfilebrowsing", "Paused")
        if (item.kind === "external" && item.active && item.totalBytes > 0)
            return item.progress + "%"
        if (item.status === "running" || item.status === "queued")
            return ""
        if (item.status === "failed")
            return i18nd("mauikitfilebrowsing", "Failed")
        return ""
    }

    function operationDetails(item)
    {
        if (item.status === "queued")
            return i18nd("mauikitfilebrowsing", "Waiting")

        if (item.status === "failed")
            return item.error || i18nd("mauikitfilebrowsing", "The operation failed")

        if (item.totalBytes <= 0)
            return item.status === "paused"
                    ? ""
                    : i18nd("mauikitfilebrowsing", "Preparing operation…")

        let details = i18nd("mauikitfilebrowsing", "%1 of %2", Maui.Handy.formatSize(item.processedBytes), Maui.Handy.formatSize(item.totalBytes))
        if (item.speed > 0)
        {
            details += i18nd("mauikitfilebrowsing", " • %1/s", Maui.Handy.formatSize(item.speed))
            if (item.processedBytes < item.totalBytes)
            {
                const left = Math.ceil((item.totalBytes - item.processedBytes) / item.speed)
                details += i18nd("mauikitfilebrowsing", " • %1 left", Maui.Handy.formatTime(left))
            }
        }
        return details
    }

    function operationDestination(item)
    {
        if (item.kind === "external")
            return item.sourceName
        return item.destination && item.destination.length > 0
                ? i18nd("mauikitfilebrowsing", "Destination: %1", item.destination)
                : ""
    }

    function summaryText()
    {
        if (FB.FileOperation.activeCount > 0 && FB.FileOperation.queuedCount > 0)
            return i18nd("mauikitfilebrowsing", "%1 active • %2 waiting", FB.FileOperation.activeCount, FB.FileOperation.queuedCount)
        if (FB.FileOperation.activeCount > 0)
            return i18np("%1 active", "%1 active", FB.FileOperation.activeCount)
        if (FB.FileOperation.queuedCount > 0)
            return i18np("%1 waiting", "%1 waiting", FB.FileOperation.queuedCount)
        return ""
    }

    Timer
    {
        id: dialogOpenTimer
        interval: control.dialogOpenDelay
        repeat: false

        onTriggered:
        {
            if (!control.visible && FB.FileOperation.operationCount > 0)
                control.open()
        }
    }

    onAboutToShow: positionNextToAnchor()
    onOpened: schedulePosition()
    onClosed:
    {
        if (FB.FileOperation.operationCount === 0)
            control.synchronizeOperationModels(FB.FileOperation.operationSnapshot())
        control.lastSummaryText = ""
    }
    onWidthChanged: schedulePosition()
    onHeightChanged: schedulePosition()

    Connections
    {
        target: control.anchorItem

        function onXChanged() { control.schedulePosition() }
        function onYChanged() { control.schedulePosition() }
        function onVisibleChanged() { control.schedulePosition() }
        function onWidthChanged() { control.schedulePosition() }
        function onHeightChanged() { control.schedulePosition() }
    }

    Connections
    {
        target: control.parent

        function onWidthChanged() { control.schedulePosition() }
        function onHeightChanged() { control.schedulePosition() }
    }

    stack: ColumnLayout
    {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.margins: Maui.Style.contentMargins
        spacing: Maui.Style.space.small

        ListModel { id: activeModel }
        ListModel { id: waitingModel }

        Maui.SectionItem
        {
            id: activeSection
            visible: activeModel.count > 0 || operationSummaryRow.visible
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: implicitHeight
            Layout.minimumHeight: Math.min(implicitHeight, Math.max(0,
                control.maxHeight - Maui.Style.contentMargins * 2
                - (waitingOperationsCard.visible ? waitingOperationsCard.Layout.minimumHeight + Maui.Style.space.small : 0)))
            flat: false
            clip: true
            padding: Maui.Style.contentMargins
            spacing: Maui.Style.space.small
            template.visible: false
            background: Rectangle
            {
                color: Maui.Theme.alternateBackgroundColor
                radius: Maui.Style.radiusV
                border.color: Qt.alpha(Maui.Theme.textColor, 0.10)
            }

            Maui.ListBrowser
            {
                id: activeOperationsScroll
                // Let the view finish laying out delegates before resizing its parent.
                property real measuredContentHeight
                implicitHeight: measuredContentHeight + topPadding + bottomPadding
                Binding on measuredContentHeight
                {
                    delayed: true
                    value: activeOperationsScroll.contentHeight
                }
                visible: activeModel.count > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: currentItem ? Math.min(implicitHeight, currentItem.implicitHeight + topPadding + bottomPadding) : 0
                Layout.preferredHeight: implicitHeight
                padding: 0
                topPadding: Maui.Style.space.small
                bottomPadding: Maui.Style.space.small
                rightPadding: control.operationScrollBarWidth
                spacing: Maui.Style.space.small + topPadding + bottomPadding
                clip: true
                verticalScrollBarPolicy: ScrollBar.AsNeeded
                flickable.interactive: true
                model: activeModel

                delegate: ColumnLayout
                {
                    required property int index
                    required property int operationId
                    readonly property var operationData: control.operationSnapshot && control.delegateOperation(operationId)
                    width: ListView.view.width
                    spacing: Maui.Style.space.small

                    Maui.ListItemTemplate
                    {
                        Layout.fillWidth: true
                        text1: control.operationTitle(operationData)
                        text2: control.operationDestination(operationData)
                        text3: control.operationStatus(operationData)
                        iconVisible: false
                        iconSizeHint: Maui.Style.iconSizes.medium
                        label3.font: Maui.Style.defaultFont
                        label3.opacity: 1
                        rightLabels.Layout.fillWidth: false
                        rightLabels.Layout.minimumWidth: Math.min(label3.implicitWidth, width / 2)
                    }

                    RowLayout
                    {
                        Layout.fillWidth: true

                        ProgressBar
                        {
                            visible: operationData.totalBytes > 0
                            Layout.fillWidth: true
                            from: 0
                            to: 100
                            value: operationData.progress
                        }

                        ToolButton
                        {
                            visible: operationData.pauseSupported
                            enabled: operationData.active
                            display: ToolButton.IconOnly
                            icon.name: operationData.paused ? "media-playback-start" : "media-playback-pause"
                            text: operationData.paused
                                  ? i18nd("mauikitfilebrowsing", "Resume transfer")
                                  : i18nd("mauikitfilebrowsing", "Pause transfer")
                            onClicked: operationData.paused
                                       ? FB.FileOperation.resumeOperation(operationData.id)
                                       : FB.FileOperation.pauseOperation(operationData.id)
                            ToolTip.visible: hovered
                            ToolTip.text: text
                        }

                        ToolButton
                        {
                            visible: operationData.canCancel
                            enabled: operationData.canCancel
                            display: ToolButton.IconOnly
                            icon.name: operationData.active ? "dialog-cancel" : "edit-clear"
                            text: operationData.active
                                  ? i18nd("mauikitfilebrowsing", "Cancel transfer")
                                  : i18nd("mauikitfilebrowsing", "Cancel queued transfer")
                            onClicked: FB.FileOperation.cancelOperation(operationData.id)
                            ToolTip.visible: hovered
                            ToolTip.text: text
                        }
                    }

                    Label
                    {
                        Layout.fillWidth: true
                        text: control.operationDetails(operationData)
                        elide: Text.ElideRight
                    }

                    Maui.Separator
                    {
                        visible: index < activeModel.count - 1
                        Layout.fillWidth: true
                        weight: Maui.Separator.Weight.Light
                    }
                }
            }

            Maui.Separator
            {
                id: activeSummarySeparator
                visible: activeOperationsScroll.visible && operationSummaryRow.visible
                Layout.fillWidth: true
                weight: Maui.Separator.Weight.Light
            }

            RowLayout
            {
                id: operationSummaryRow
                visible: FB.FileOperation.activeCount > 0 || FB.FileOperation.queuedCount > 0 || control.lastSummaryText.length > 0
                Layout.fillWidth: true

                Label
                {
                    Layout.fillWidth: true
                    text: FB.FileOperation.operationCount > 0 ? control.summaryText() : control.lastSummaryText
                }

                Button
                {
                    display: Button.TextOnly
                    Maui.Controls.status: Maui.Controls.Negative
                    text: i18nd("mauikitfilebrowsing", "Cancel All")
                    onClicked: FB.FileOperation.cancelAll()
                    ToolTip.visible: hovered
                    ToolTip.text: text
                }
            }
        }

        Maui.SectionItem
        {
            id: waitingOperationsCard
            visible: waitingModel.count > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: implicitHeight
            Layout.minimumHeight: topPadding + bottomPadding + waitingOperationsScroll.Layout.minimumHeight
                + (failedSummaryRow.visible ? failedSummaryRow.implicitHeight + failedOperationsSeparator.implicitHeight + spacing * 2 : 0)
            flat: false
            clip: true
            padding: Maui.Style.contentMargins
            template.visible: false
            background: Rectangle
            {
                color: Maui.Theme.alternateBackgroundColor
                radius: Maui.Style.radiusV
                border.color: Qt.alpha(Maui.Theme.textColor, 0.10)
            }

            Maui.ListBrowser
            {
                id: waitingOperationsScroll
                // Let the view finish laying out delegates before resizing its parent.
                property real measuredContentHeight
                implicitHeight: measuredContentHeight + topPadding + bottomPadding
                Binding on measuredContentHeight
                {
                    delayed: true
                    value: waitingOperationsScroll.contentHeight
                }
                visible: waitingModel.count > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: currentItem ? Math.min(implicitHeight, currentItem.implicitHeight + topPadding + bottomPadding) : 0
                Layout.preferredHeight: implicitHeight
                padding: 0
                topPadding: Maui.Style.space.small
                bottomPadding: Maui.Style.space.small
                rightPadding: control.operationScrollBarWidth
                spacing: Maui.Style.space.small + topPadding + bottomPadding
                clip: true
                verticalScrollBarPolicy: ScrollBar.AsNeeded
                flickable.interactive: true
                model: waitingModel

                delegate: Item
                {
                    required property int index
                    required property int operationId
                    readonly property var operationData: control.operationSnapshot && control.delegateOperation(operationId)
                    width: ListView.view.width
                    implicitHeight: operationContent.implicitHeight

                    ColumnLayout
                    {
                        id: operationContent
                        width: parent.width
                        spacing: Maui.Style.space.small

                        Maui.ListItemTemplate
                        {
                            Layout.fillWidth: true
                            text1: control.operationTitle(operationData)
                            text2: control.operationDestination(operationData)
                            text3: control.operationStatus(operationData)
                            iconVisible: false
                            iconSizeHint: Maui.Style.iconSizes.small
                            label3.font: Maui.Style.defaultFont
                            label3.opacity: 1
                            rightLabels.Layout.fillWidth: false
                            rightLabels.Layout.minimumWidth: Math.min(label3.implicitWidth, width / 2)
                        }

                    RowLayout
                    {
                        visible: operationData.status === "failed"
                        Layout.fillWidth: true

                        Maui.FlexSectionItem
                        {
                            Layout.fillWidth: true
                            flat: false
                            Maui.Theme.colorSet: Maui.Theme.View
                            Maui.Theme.inherit: false
                            iconSource: "emblem-error"
                            label1.text: i18nd("mauikitfilebrowsing", "Operation failed")
                            label2.text: control.operationDetails(operationData)
                            label2.wrapMode: Text.Wrap
                        }

                        ToolButton
                        {
                            enabled: operationData.canClear
                            display: ToolButton.IconOnly
                            icon.name: "edit-clear"
                            text: i18nd("mauikitfilebrowsing", "Clear operation")
                            onClicked: FB.FileOperation.clearOperation(operationData.id)
                            ToolTip.visible: hovered
                            ToolTip.text: text
                        }
                    }

                    Maui.Separator
                    {
                        visible: index < waitingModel.count - 1
                        Layout.fillWidth: true
                        weight: Maui.Separator.Weight.Light
                    }
                    }
                }
            }

            Maui.Separator
            {
                id: failedOperationsSeparator
                visible: failedSummaryRow.visible
                Layout.fillWidth: true
                weight: Maui.Separator.Weight.Light
            }

            RowLayout
            {
                id: failedSummaryRow
                visible: control.failedOperationCount > 0
                Layout.fillWidth: true

                Label
                {
                    Layout.fillWidth: true
                    text: i18np("%1 failed", "%1 failed", control.failedOperationCount)
                }

                Button
                {
                    text: i18nd("mauikitfilebrowsing", "Clear All")
                    Maui.Controls.status: Maui.Controls.Normal
                    onClicked:
                    {
                        const failedIds = control.operationSnapshot.failedIds
                        for (const id of failedIds)
                            FB.FileOperation.clearOperation(id)
                    }
                    ToolTip.visible: hovered
                    ToolTip.text: text
                }
            }
        }
    }

    Maui.PopupPage
    {
        id: conflictDialog
        property int operationId: -1
        property string conflictDestination: ""
        property string conflictKind: ""
        property bool canRename: false
        property bool batchPaste: false
        readonly property bool canCancelPaste: batchPaste && operationId >= 0
                                               && (visible || (renaming && renameEditor !== null && renameEditor.visible))
        property string conflictMessage: i18nd("mauikitfilebrowsing", "A file named “%1” already exists here.", control.conflictItemName(conflictDestination))
        property bool closeHandled: false
        property bool renaming: false
        property var renameEditor: null
        property double editorStart: 0
        property double responseStart: 0
        property double promptStart: 0

        onOpened:
        {
            const now = Date.now()
            console.info("conflict rename", operationId, "prompt_open_ms", now - promptStart,
                         "response_to_prompt_ms", responseStart ? now - responseStart : "n/a")
            responseStart = 0
        }

        onClosed:
        {
            if (closeHandled)
            {
                closeHandled = false
                return
            }

            const id = operationId
            operationId = -1
            if (id >= 0)
                FB.FileOperation.resolveConflict(id, false)
        }

        widthHint: 0.9
        maxWidth: Maui.Style.units.gridUnit * 22
        maxHeight: Maui.Style.units.gridUnit * 32
        height: Math.min(implicitHeight, maxHeight)
        title: i18nd("mauikitfilebrowsing", "File Already Exists")
        persistent: false
        closePolicy: Popup.CloseOnPressOutside | (batchPaste ? Popup.NoAutoClose : Popup.CloseOnEscape)

        header: Maui.DialogHeader
        {
            width: parent ? parent.width : implicitWidth
            title: conflictDialog.title
            onCloseRequested: conflictDialog.cancelConflict()
        }

        actions: [
            Action
            {
                text: i18nd("mauikitfilebrowsing", "Cancel")
                onTriggered: conflictDialog.batchPaste ? conflictDialog.cancelPaste() : conflictDialog.cancelConflict()
            },
            Action
            {
                Maui.Controls.status: replaceConflicts || !conflictDialog.canRename ? Maui.Controls.Negative : Maui.Controls.Positive
                text: replaceConflicts || !conflictDialog.canRename ? i18nd("mauikitfilebrowsing", "Replace") : i18nd("mauikitfilebrowsing", "Rename")
                onTriggered: conflictDialog.activatePrimaryAction()
            }
        ]

        function cancelPaste(closeEditor = true)
        {
            if (!batchPaste || operationId < 0)
                return

            const id = operationId
            operationId = -1
            if (renaming && closeEditor)
                renameEditor.reject()
            FB.FileOperation.cancelPaste(id)
        }

        function cancelConflict()
        {
            close()
        }

        function activatePrimaryAction()
        {
            const id = operationId
            if (replaceConflicts || !canRename)
            {
                closeHandled = true
                operationId = -1
                close()
                FB.FileOperation.resolveConflict(id, true)
                return
            }

            if (renaming)
                return
            editorStart = Date.now()
            renaming = true
            const name = control.conflictItemName(conflictDestination)
            const suggestedName = FB.FileOperation.conflictRenameSuggestion(id)
            const suggested = Date.now()
            closeHandled = true
            close()
            if (!renameEditor)
                renameEditor = renameConflictDialogComponent.createObject(control)
            renameEditor.operationId = id
            renameEditor.textEntry.text = suggestedName || name
            console.info("conflict rename", id, "suggestion_ms", suggested - editorStart,
                         "editor_setup_ms", Date.now() - suggested)
            renameEditor.open()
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

            RowLayout
            {
                Layout.fillWidth: true
                spacing: Maui.Style.space.small

                Maui.IconItem
                {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 64
                    iconSource: "dialog-warning"
                    iconSizeHint: 32
                }

                Label
                {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    text: conflictDialog.conflictMessage
                    color: Maui.Theme.textColor
                    wrapMode: Text.WordWrap
                }
            }

            Shortcut
            {
                enabled: conflictDialog.visible && conflictDialog.batchPaste && !conflictDialog.renaming
                sequence: "Esc"
                autoRepeat: false
                onActivated: conflictDialog.cancelPaste()
            }
        }
    }

    property MouseArea pasteBackButton: MouseArea
    {
        parent: conflictDialog.canCancelPaste ? control.Overlay.overlay : null
        anchors.fill: parent
        visible: conflictDialog.canCancelPaste
        z: Math.max(conflictDialog.z, conflictDialog.renameEditor ? conflictDialog.renameEditor.z : 0) + 1
        acceptedButtons: Qt.BackButton
        onPressed: conflictDialog.cancelPaste()
    }

    Component
    {
        id: renameConflictDialogComponent

        Maui.InputDialog
        {
            id: _renameConflictDialog
            Binding
            {
                target: _renameConflictDialog
                property: "closePolicy"
                when: conflictDialog.batchPaste
                value: Popup.CloseOnPressOutside
            }
            textEntry.icon.source: template.iconSource
            Binding
            {
                target: _renameConflictDialog.footer.contentItem
                property: "layoutDirection"
                value: Qt.RightToLeft
            }
            template.iconSizeHint: 32
            template.iconVisible: true
            Binding
            {
                target: _renameConflictDialog.textEntry.Maui.Controls
                property: "title"
                value: i18nd("mauikitfilebrowsing", "Name")
            }
            readonly property string nameError:
            {
                const name = textEntry.text.trim()
                if (name.length === 0)
                    return i18nd("mauikitfilebrowsing", "Enter a file name.")
                if (name === "." || name === "..")
                    return i18nd("mauikitfilebrowsing", "Choose a name other than . or ..")
                if (/[\/\\\x00-\x1F\x7F]/.test(name))
                    return i18nd("mauikitfilebrowsing", "The name cannot contain slashes, backslashes, or control characters.")
                return ""
            }
            Binding
            {
                target: _renameConflictDialog.textEntry.Maui.Controls
                property: "subtitle"
                value: _renameConflictDialog.nameError
            }
            Binding
            {
                target: _renameConflictDialog.textEntry.Maui.Controls
                property: "status"
                value: _renameConflictDialog.nameError.length > 0 ? Maui.Controls.Negative : Maui.Controls.Normal
            }
            textEntry.placeholderText: i18nd("mauikitfilebrowsing", "notes.txt")
            textEntry.inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
            Component.onCompleted:
            {
                // The standard Cancel button already closes the editor.
                standardButton(Dialog.Cancel).clicked.connect(() => conflictDialog.cancelPaste(false))
                const renameButton = standardButton(Dialog.Ok)
                renameButton.text = i18nd("mauikitfilebrowsing", "Rename")
                renameButton.enabled = Qt.binding(() => _renameConflictDialog.nameError.length === 0)
            }
            padding: 0
            spacing: Maui.Style.space.small
            width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
            height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
            Binding
            {
                target: _renameConflictDialog.contentItem
                property: "rightPadding"
                value: Maui.Style.contentMargins + _renameConflictDialog.contentItem.effectiveScrollBarWidth
            }
            Binding
            {
                target: _renameConflictDialog.footer
                property: "padding"
                value: Maui.Style.contentMargins
            }
            property int operationId: -1

            title: i18nd("mauikitfilebrowsing", "Rename")
            message: i18nd("mauikitfilebrowsing", "Enter a new name for the file.")
            template.iconSource: "edit-rename"

            Shortcut
            {
                enabled: _renameConflictDialog.visible && conflictDialog.batchPaste
                sequence: "Esc"
                autoRepeat: false
                onActivated: conflictDialog.cancelPaste()
            }

            property string submittedName: ""
            onOpened: console.info("conflict rename", operationId, "click_to_editor_ms", Date.now() - conflictDialog.editorStart)
            onAboutToHide: conflictDialog.responseStart = Date.now()
            onFinished: (name) => submittedName = name
            onClosed: Qt.callLater(control.finishConflictRename, _renameConflictDialog)
        }
    }

    Connections
    {
        target: FB.FileOperation

        function onOperationAdded(id)
        {
            Qt.callLater(control.scheduleDialogOpen)
        }

        function onOperationsChanged()
        {
            const start = Date.now()
            const snapshot = FB.FileOperation.operationSnapshot()
            const snapshotReady = Date.now()
            if (FB.FileOperation.operationCount === 0)
            {
                dialogOpenTimer.stop()
                control.synchronizeConflictDialog(snapshot)
                if (control.visible)
                    control.close()
                else
                    control.synchronizeOperationModels(snapshot)
                return
            }

            control.synchronizeOperationModels(snapshot)
            const modelsReady = Date.now()
            control.synchronizeConflictDialog(snapshot)
            const end = Date.now()
            const conflict = conflictDialog.renaming || conflictDialog.visible || conflictDialog.responseStart
            if (conflictDialog.responseStart || (end - start >= 16 && (conflict || FB.FileOperation.operation === "paste")))
                console.info(conflict ? "conflict rename" : "paste queue", conflictDialog.operationId, "rows", FB.FileOperation.operationCount,
                             "snapshot_ms", snapshotReady - start, "models_ms", modelsReady - snapshotReady,
                             "prompt_sync_ms", end - modelsReady)
            control.lastSummaryText = control.summaryText()

            if (!control.visible && dialogOpenTimer.running && control.dialogShouldOpenImmediately())
            {
                dialogOpenTimer.stop()
                control.open()
                return
            }

            if (control.visible)
                control.schedulePosition()
        }

        function onFinished(success)
        {
            if (FB.FileOperation.operationCount === 0)
            {
                dialogOpenTimer.stop()
                control.close()
            }
            else if (!control.visible && (!success || control.dialogShouldOpenImmediately()))
            {
                dialogOpenTimer.stop()
                control.open()
            }
        }
    }
}
