import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// One tab: a location, its history, its view state and its selection.
// Everything a tab knows lives here, which is what lets windows hold several
// independent ones and lets a new window start from a clean copy.
FocusScope {
    id: root

    property string path: ""
    property string pendingSelection: ""

    // Inside the file chooser: opening a file picks it instead of launching
    // it, the tree view stays off (a picked row must be in the listing it
    // came from), and rows the chosen file type rules out are dimmed.
    property bool pickerMode: false
    property PickerFilter pickerFilter: null
    // Choosing a folder: files are not listed at all.
    property bool foldersOnly: false
    signal fileChosen(string path)

    // The dimming the views apply, one rule for both.
    function pickerDims(name, contentType, isDir) {
        return pickerFilter !== null && pickerFilter.revision >= 0
            && !pickerFilter.matches(name, contentType, isDir);
    }
    // Non-empty turns the tab into search results for this query under
    // `path`. The window's search bar owns the editing; this is the state.
    property string searchQuery: ""
    // Full-text search against the localsearch index instead of the
    // filename walk. Sticky per tab, like the view mode.
    property bool searchContent: false
    // The search-filter popover's state — sticky per tab, like searchContent.
    property string searchDateKind: "modified"
    property string searchDateRange: "any"
    property string searchTypeFilter: "any"

    // Expandable folders (Nautilus's use-tree-view) only make sense over a
    // real directory listing in the list view; everywhere else the flat
    // proxy serves as always.
    readonly property bool treeActive: viewMode === "list" && Settings.useTreeView && !pickerMode
        && searchQuery === "" && !viewingStarred && !viewingNetwork
    // The model the views and every helper below speak to. The two carry the
    // same roles and the same invokable surface, so nothing downstream knows
    // which is live.
    readonly property var files: treeActive ? treeModel : proxy
    readonly property alias history: history
    readonly property string title: path === "/" ? "/" : Platform.baseName(path)
    readonly property int selectionCount: Object.keys(selectedNames).length
    readonly property bool searching: searchQuery !== "" && searchModel.searching
    readonly property string statusText: {
        if (searchQuery !== "") {
            if (searchModel.unavailableReason)
                return searchModel.unavailableReason;
            const found = files.count === 1 ? "1 result" : files.count + " results";
            if (searchModel.searching)
                return "Searching — " + found + " so far";
            return searchModel.capped ? found + " (stopped early — narrow the search)"
                                      : found;
        }
        if (dirModel.errorMessage)
            return dirModel.errorMessage;
        if (dirModel.loading)
            return "Loading…";
        const total = files.count;
        const items = total === 1 ? "1 item" : total + " items";
        // One item selected: name it, Nautilus-style, so a long name and its
        // copy can be told apart without opening Properties.
        if (selectionCount === 1) {
            const row = files.proxyRowForName(Object.keys(selectedNames)[0]);
            if (row >= 0) {
                const detail = files.valueAt(row, "isDir")
                    ? Platform.formatItemCount(files.valueAt(row, showHidden ? "itemCountAll" : "itemCount"))
                    : Platform.formatSize(files.valueAt(row, "size"));
                return "“" + files.valueAt(row, "displayName") + "” selected (" + detail + ")";
            }
        }
        return selectionCount > 0 ? items + ", " + selectionCount + " selected" : items;
    }

    // View state. The default follows the Settings store, which switching
    // views writes back — Nautilus's default-folder-viewer behaviour.
    property string viewMode: Settings.defaultViewMode
    // Remembered in Settings, so every tab and window shares one size per
    // view and it survives a restart.
    readonly property int iconZoom: Settings.iconZoom
    readonly property int listZoom: Settings.listZoom
    readonly property int zoom: viewMode === "list" ? listZoom : iconZoom
    readonly property var zoomLevels: viewMode === "list"
        ? [16, 18, 24, 32, 48, 64] : [32, 48, 64, 80, 96, 112, 128]
    readonly property int minimumZoom: zoomLevels[0]
    readonly property int maximumZoom: zoomLevels[zoomLevels.length - 1]
    readonly property int defaultZoom: viewMode === "list" ? 18 : 64
    property bool showHidden: Settings.showHiddenFiles
    // Start from the last sort chosen anywhere; choosing one (view-options
    // menu or a column header) writes it back, like the view mode.
    readonly property var sortKeys: ({
        name: FileSortFilterModel.ByName, size: FileSortFilterModel.BySize,
        type: FileSortFilterModel.ByType, owner: FileSortFilterModel.ByOwner,
        group: FileSortFilterModel.ByGroup, permissions: FileSortFilterModel.ByPermissions,
        modified: FileSortFilterModel.ByModified, created: FileSortFilterModel.ByCreated,
        accessed: FileSortFilterModel.ByAccessed
    })
    property int sortKey: sortKeys[Settings.sortOrder]
    property bool sortDescending: Settings.sortReversed

    onSortKeyChanged: {
        const order = Object.keys(sortKeys).find(id => sortKeys[id] === sortKey);
        if (order && order !== Settings.sortOrder)
            Settings.sortOrder = order;
    }
    onSortDescendingChanged: {
        if (sortDescending !== Settings.sortReversed)
            Settings.sortReversed = sortDescending;
    }

    // Ctrl+H / menus flip showHidden; persist it like the view mode so new
    // tabs and restarts start where the user left off (Nautilus's
    // show-hidden-files). The guard avoids echoing our own write back.
    onShowHiddenChanged: {
        if (showHidden !== Settings.showHiddenFiles)
            Settings.showHiddenFiles = showHidden;
    }

    Connections {
        target: Settings
        function onChanged() {
            if (root.showHidden !== Settings.showHiddenFiles)
                root.showHidden = Settings.showHiddenFiles;
        }
    }

    // Selection is a plain set keyed by filename. Names are stable within a
    // directory, so a selection survives re-sorting and in-place model updates
    // that row indices would not.
    property var selectedNames: Object.create(null)
    property int currentIndex: -1
    property int anchorIndex: -1
    property string changingCurrentName: ""
    property string changingAnchorName: ""

    signal contextMenuRequested()
    // The tab's location needs mounting first — the window runs the mount
    // (and its credential dialog) and reloads on success.
    signal mountNeeded(string location)
    // A drop decided what should move or copy where; the window runs it
    // through the same conflict handling as paste.
    signal transferRequested(var sources, string destination, bool isMove)
    // Space found no previewer (Sushi not installed). Nothing else happens —
    // a look-only key must never open or extract — the window says why.
    signal previewUnavailable()

    readonly property bool viewingStarred: path === "starred:///"
    readonly property bool viewingNetwork: path === "network:///"
    // Recent rows are pointers: recent:///<id> URIs that no file operation
    // can act on. Everything that leaves this tab — selection, activation,
    // drags — resolves them to the target file, as Nautilus does. Trash rows
    // also carry a target-uri (into Trash/files) but must NOT be resolved:
    // restore and delete need the trash:// URI.
    readonly property bool viewingRecent: path === "recent:///"

    // Batch rename works on a real directory listing only: search results,
    // starred and network rows come from many places (or aren't files), so
    // one folder's name list can't answer their conflicts. A tree selection
    // spans folders, which is the same problem.
    readonly property bool batchRenamable: searchQuery === "" && !viewingStarred
        && !viewingNetwork && !treeActive
        && path !== "trash:///" && path !== "recent:///"

    DirectoryModel {
        id: dirModel
        // starred:/// and network:/// are ours, not GIO's — the directory
        // model must not be asked to enumerate them.
        path: root.viewingStarred || root.viewingNetwork ? "" : root.path
        // Same three-way policy shape as thumbnails: a remote mount only
        // counts folders when the preference says all locations.
        countItems: Settings.showDirectoryItemCounts === "always"
                 || (Settings.showDirectoryItemCounts === "local-only"
                     && Platform.isLocal(root.path))
        onNeedsMount: location => root.mountNeeded(location)
    }

    SearchModel {
        id: searchModel
        rootLocation: root.path
        query: root.searchQuery
        contentMode: root.searchContent
        recursion: Settings.searchInSubfolders
        dateKind: root.searchDateKind
        dateRange: root.searchDateRange
        typeFilter: root.searchTypeFilter
    }

    StarredModel {
        id: starredModel
        store: StarredStore
        active: root.viewingStarred
    }

    NetworkModel {
        id: networkModel
        store: ServerStore
        active: root.viewingNetwork
    }

    FileSortFilterModel {
        id: proxy
        // The views never know which model is underneath — search results,
        // the starred listing and the network view speak the same roles,
        // sort by the same columns, and keep selection working because
        // their name role is unique (relative path / URI respectively).
        sourceModel: root.searchQuery !== "" ? searchModel
                   : root.viewingStarred ? starredModel
                   : root.viewingNetwork ? networkModel : dirModel
        showHidden: root.showHidden
        foldersOnly: root.foldersOnly
        sortKey: root.sortKey
        sortDescending: root.sortDescending
        // Nautilus preference, false out of the box: folders sort with the
        // files unless the user asks otherwise.
        foldersFirst: Settings.sortFoldersFirst
    }

    DirectoryTreeModel {
        id: treeModel
        // The tab's own dirModel is the root — one listing, one monitor,
        // whichever projection is on screen.
        rootModel: dirModel
        sortKey: root.sortKey
        sortDescending: root.sortDescending
        foldersFirst: Settings.sortFoldersFirst
        showHidden: root.showHidden
    }

    NavigationHistory {
        id: history
    }

    Component.onCompleted: history.visit(root.path)

    onPathChanged: {
        clearSelection();
        currentIndex = -1;
        searchQuery = ""; // navigating away is leaving the search
        // GitHub #47: letters typed in the folder being left are not the
        // start of a name in this one. Without this, "code", Enter, "fun"
        // typed without a pause looked for "codefun" and found nothing.
        typeAhead.prefix = "";
        resetTimer.stop();
        if (history.current !== path)
            history.visit(path);
    }

    onSearchQueryChanged: {
        clearSelection();
        currentIndex = -1;
    }

    // A path handed in from the CLI or a D-Bus reveal names a file to select,
    // but the listing has to exist first.
    Connections {
        target: dirModel
        function onLoadingChanged() {
            if (dirModel.loading || !root.pendingSelection)
                return;
            const row = files.proxyRowForName(root.pendingSelection);
            root.pendingSelection = "";
            if (row >= 0) {
                root.selectOnly(files.valueAt(row, "name"));
                root.currentIndex = row;
                root.positionAt(row);
            }
        }
    }

    // Names survive sorting; removed/filtered rows must not leave stale
    // selections or make keyboard navigation silently point at another file.
    function rememberNavigation() {
        changingCurrentName = currentIndex >= 0 ? (files.valueAt(currentIndex, "name") || "") : "";
        changingAnchorName = anchorIndex >= 0 ? (files.valueAt(anchorIndex, "name") || "") : "";
    }

    function reconcileSelection() {
        const next = Object.create(null);
        let retained = 0;
        let current = -1;
        let anchor = -1;
        // Scan the visible rows once, including while DirectoryModel is
        // between batched removals and has not rebuilt its name index yet.
        if (selectionCount || changingCurrentName || changingAnchorName) {
            for (let row = 0; row < files.count; ++row) {
                const name = files.valueAt(row, "name");
                if (selectedNames[name] === true) {
                    next[name] = true;
                    ++retained;
                }
                if (name === changingCurrentName)
                    current = row;
                if (name === changingAnchorName)
                    anchor = row;
            }
        }
        if (retained !== selectionCount)
            selectedNames = next;
        currentIndex = current;
        anchorIndex = anchor;
    }

    Connections {
        target: root.files
        function onRowsAboutToBeRemoved() { root.rememberNavigation(); }
        function onRowsAboutToBeInserted() { root.rememberNavigation(); }
        function onLayoutAboutToBeChanged() { root.rememberNavigation(); }
        function onModelAboutToBeReset() { root.rememberNavigation(); }
        function onRowsRemoved() { root.reconcileSelection(); }
        function onRowsInserted() { root.reconcileSelection(); }
        function onLayoutChanged() { root.reconcileSelection(); }
        function onModelReset() { root.reconcileSelection(); }
    }

    // ---- navigation -------------------------------------------------------

    function navigate(target) {
        if (!target)
            return;
        // A local path is checked synchronously; a URI is taken on trust —
        // stat-ing smb:// here would freeze the UI on the network, and the
        // model reports an unreachable location in the status line anyway.
        if (!Platform.isNavigable(target))
            return;
        root.path = target;
    }

    function goBack() {
        const target = history.goBack();
        if (target)
            root.path = target;
    }

    function goForward() {
        const target = history.goForward();
        if (target)
            root.path = target;
    }

    function goUp() {
        const parent = Platform.parentPath(root.path);
        if (parent)
            navigate(parent);
    }

    function activate(row) {
        if (row < 0 || row >= files.count)
            return;
        const target = actionPathAt(row);
        if (files.valueAt(row, "isDir")) {
            navigate(target);
        } else if (pickerMode) {
            root.fileChosen(target);
        } else if (Platform.activationExtracts(files.valueAt(row, "contentType"))) {
            // Nautilus 50: opening an archive extracts it, but only when the
            // file manager itself is the type's default handler (post-cutover
            // here). Until then the default app gets it like any other file.
            FileOperations.extractHere([target], root.path);
        } else {
            Platform.openPath(target);
        }
    }

    function reload() { dirModel.reload(); }

    // A tailnet machine listed in this tab's Network view, by its bare SFTP
    // address: its name, and the address that signs in under a login name.
    function tailnetMachineName(location) { return networkModel.tailnetMachineName(location); }
    function tailnetLoginAddress(location, user) { return networkModel.tailnetLoginAddress(location, user); }
    function isTailnetMachineTop(location) { return networkModel.isTailnetMachineTop(location); }

    // Quick Look (Space): the one selected item, or the current row, in the
    // system previewer. `toggle` makes a second Space close it.
    function previewRow() {
        if (selectionCount === 1)
            return files.proxyRowForName(Object.keys(selectedNames)[0]);
        return selectionCount === 0 ? currentIndex : -1;
    }

    function preview(toggle) {
        const row = previewRow();
        if (row < 0 || row >= files.count)
            return;
        if (Previewer.show(actionPathAt(row), toggle))
            Previewer.owner = root;
        else
            root.previewUnavailable();
    }

    // With the preview up, it follows the selection of the tab that opened
    // it, as in Nautilus — other tabs and windows stay put.
    onSelectedNamesChanged: {
        const row = previewRow();
        if (Previewer.visible && Previewer.owner === root && selectionCount === 1 && row >= 0)
            Previewer.show(actionPathAt(row), false);
    }

    // Arrow keys pressed inside the preview window step this tab's selection
    // (GtkDirectionType), and the preview follows through the handler above.
    Connections {
        target: Previewer
        enabled: Previewer.owner === root
        function onSelectionEvent(direction) {
            const vertical = root.viewMode === "icon" ? root.viewColumns : 1;
            const step = [1, -1, -vertical, vertical, -1, 1][direction];
            // From the item being previewed — the keyboard cursor may sit
            // elsewhere after a click.
            const from = root.previewRow();
            if (step !== undefined && from >= 0)
                root.setCurrent(Math.max(0, Math.min(root.files.count - 1, from + step)), false);
        }
    }

    // A drop landed. Turns the drag's URLs into locations, asks DragDrop what
    // the drop means — the same rule the hint showed while it hovered — and
    // hands the transfer up.
    function requestDrop(urls, destination) {
        const paths = Platform.locationsFromUrls(urls);
        const action = DragDrop.actionFor(paths, destination);
        if (action === "")
            return;
        root.transferRequested(paths, destination, action === "move");
    }

    // ---- selection --------------------------------------------------------

    function isSelected(name) { return selectedNames[name] === true; }

    function clearSelection() {
        selectedNames = Object.create(null);
        anchorIndex = -1;
    }

    function selectOnly(name) {
        const next = Object.create(null);
        next[name] = true;
        selectedNames = next;
        anchorIndex = files.proxyRowForName(name);
    }

    function toggleSelection(name) {
        const next = Object.assign(Object.create(null), selectedNames);
        if (next[name] === true)
            delete next[name];
        else
            next[name] = true;
        selectedNames = next;
        anchorIndex = files.proxyRowForName(name);
    }

    function selectNames(names) {
        const next = Object.create(null);
        for (let i = 0; i < names.length; ++i)
            next[names[i]] = true;
        selectedNames = next;
    }

    function selectRange(first, last) {
        const next = Object.create(null);
        for (let row = Math.max(0, first); row <= Math.min(files.count - 1, last); ++row)
            next[files.valueAt(row, "name")] = true;
        selectedNames = next;
    }

    function extendSelectionTo(row) {
        if (anchorIndex < 0)
            anchorIndex = row;
        selectRange(Math.min(anchorIndex, row), Math.max(anchorIndex, row));
    }

    function selectAll() {
        const next = Object.create(null);
        for (let row = 0; row < files.count; ++row)
            next[files.valueAt(row, "name")] = true;
        selectedNames = next;
    }

    // The path operations should act on for a row — the target file when
    // this is the Recent view, the row itself everywhere else.
    function actionPathAt(row) {
        if (viewingRecent) {
            const target = files.valueAt(row, "targetPath");
            if (target !== "")
                return target;
        }
        return files.valueAt(row, "filePath");
    }

    function selectedPaths() {
        const paths = [];
        for (let row = 0; row < files.count; ++row) {
            const name = files.valueAt(row, "name");
            if (isSelected(name))
                paths.push(actionPathAt(row));
        }
        return paths;
    }

    // The one selected row, with the type the listing already fetched. Open
    // With asks this instead of stat'ing the path: a share would stall the
    // menu on that stat, which is why a remote file used to grey the item out.
    function singleSelection() {
        let chosen = null;
        for (let row = 0; row < files.count; ++row) {
            const name = files.valueAt(row, "name");
            if (!isSelected(name))
                continue;
            if (chosen)
                return null;
            chosen = {
                path: actionPathAt(row),
                isDir: !!files.valueAt(row, "isDir"),
                contentType: files.valueAt(row, "contentType") || ""
            };
        }
        return chosen;
    }

    // What the batch rename dialog works from: the selected rows with the
    // fields name generation needs, in display order.
    function selectedItems() {
        const items = [];
        for (let row = 0; row < files.count; ++row) {
            const name = files.valueAt(row, "name");
            if (isSelected(name)) {
                items.push({ path: files.valueAt(row, "filePath"),
                             name: name,
                             modified: files.valueAt(row, "modified"),
                             isDir: files.valueAt(row, "isDir") });
            }
        }
        return items;
    }

    function allNames() { return dirModel.allNames(); }

    // Whether every selected row is an archive the engine can open — the
    // "Extract Here" gate.
    function selectionAllArchives() {
        let any = false;
        for (let row = 0; row < files.count; ++row) {
            const name = files.valueAt(row, "name");
            if (!isSelected(name))
                continue;
            if (!Platform.isArchiveType(files.valueAt(row, "contentType")))
                return false;
            any = true;
        }
        return any;
    }

    // Where the selected trash rows came from — the paths Restore puts back.
    // Rows with no recorded origin (rare, but the spec allows it) are skipped.
    function selectedOrigPaths() {
        const paths = [];
        for (let row = 0; row < files.count; ++row) {
            const name = files.valueAt(row, "name");
            if (isSelected(name)) {
                const orig = files.valueAt(row, "origPath");
                if (orig)
                    paths.push(orig);
            }
        }
        return paths;
    }

    function requestContextMenu() { root.contextMenuRequested(); }

    // ---- view helpers -----------------------------------------------------

    function positionAt(row) {
        if (viewLoader.item && viewLoader.item.positionAt)
            viewLoader.item.positionAt(row);
    }

    function setCurrent(row, extend) {
        if (row < 0 || row >= files.count)
            return;
        currentIndex = row;
        if (extend)
            extendSelectionTo(row);
        else
            selectOnly(files.valueAt(row, "name"));
        positionAt(row);
    }

    function moveCurrent(delta, extend) {
        const base = currentIndex < 0 ? (delta > 0 ? -1 : files.count) : currentIndex;
        setCurrent(Math.max(0, Math.min(files.count - 1, base + delta)), extend);
    }

    function setSort(key) {
        if (sortKey === key)
            sortDescending = !sortDescending;
        else {
            sortKey = key;
            sortDescending = false;
        }
    }

    function setZoom(value) {
        const size = Math.max(minimumZoom, Math.min(maximumZoom, value));
        if (viewMode === "list")
            Settings.listZoom = size;
        else
            Settings.iconZoom = size;
    }

    function zoomIn() {
        for (const size of zoomLevels) {
            if (size > zoom) {
                setZoom(size);
                return;
            }
        }
    }

    function zoomOut() {
        for (let i = zoomLevels.length - 1; i >= 0; --i) {
            if (zoomLevels[i] < zoom) {
                setZoom(zoomLevels[i]);
                return;
            }
        }
    }

    function resetZoom() { setZoom(defaultZoom); }

    // The list view's expander click lands here; a no-op when the tree is off.
    function toggleExpand(row) {
        if (treeActive)
            files.toggleExpanded(row);
    }

    // Columns only mean something in the grid; the list is one per row.
    readonly property int viewColumns: viewMode === "icon" && viewLoader.item
                                       ? viewLoader.item.columns : 1

    // The list view's live column ids — what is actually rendered, not what
    // Settings claims, so verify-ui asserts the whole chain.
    readonly property var listColumns: viewMode === "list" && viewLoader.item
                                       ? viewLoader.item.listColumns : []

    // Same for the icon view's captions: the rendered set, after the
    // zoom-graded reveal has had its say.
    readonly property var iconCaptions: viewMode === "icon" && viewLoader.item
                                        ? viewLoader.item.captions : []

    // The current row's rendered Size cell ("12 items" for a folder) — what
    // verify-ui reads to assert directory item counts.
    readonly property string currentSizeCell: viewMode === "list" && viewLoader.item
                                              ? viewLoader.item.currentSizeCell : ""

    // The current row's tree state, likewise read from the live delegate.
    readonly property int currentDepth: viewMode === "list" && viewLoader.item
                                        ? viewLoader.item.currentDepth : 0
    readonly property bool currentExpanded: viewMode === "list" && viewLoader.item
                                            ? viewLoader.item.currentExpanded : false

    // ---- keyboard ---------------------------------------------------------

    Keys.onPressed: event => {
        const extend = (event.modifiers & Qt.ShiftModifier) !== 0;
        // Space previews — unless the user is mid-way through typing a name,
        // where it is part of the name.
        if (event.key === Qt.Key_Space && typeAhead.prefix === ""
            && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier
                                    | Qt.MetaModifier | Qt.ShiftModifier))) {
            preview(true);
            event.accepted = true;
            return;
        }

        switch (event.key) {
        case Qt.Key_Down:
            moveCurrent(viewColumns, extend); event.accepted = true; return;
        case Qt.Key_Up:
            moveCurrent(-viewColumns, extend); event.accepted = true; return;
        case Qt.Key_Right:
            if (viewMode === "icon") { moveCurrent(1, extend); event.accepted = true; }
            else if (treeActive && currentIndex >= 0) {
                // GTK tree keys: Right expands a folder; on one already
                // expanded it steps into the first child.
                if (files.valueAt(currentIndex, "isDir")
                    && !files.valueAt(currentIndex, "expanded"))
                    files.expand(currentIndex);
                else if (files.valueAt(currentIndex, "expanded"))
                    moveCurrent(1, false);
                event.accepted = true;
            }
            return;
        case Qt.Key_Left:
            if (viewMode === "icon") { moveCurrent(-1, extend); event.accepted = true; }
            else if (treeActive && currentIndex >= 0) {
                // …and Left collapses, or from a plain row jumps to its parent.
                if (files.valueAt(currentIndex, "expanded"))
                    files.collapse(currentIndex);
                else {
                    const name = files.valueAt(currentIndex, "name") || "";
                    const cut = name.lastIndexOf("/");
                    if (cut > 0) {
                        const parentRow = files.proxyRowForName(name.slice(0, cut));
                        if (parentRow >= 0)
                            setCurrent(parentRow, false);
                    }
                }
                event.accepted = true;
            }
            return;
        case Qt.Key_Home:
            setCurrent(0, extend); event.accepted = true; return;
        case Qt.Key_End:
            setCurrent(files.count - 1, extend); event.accepted = true; return;
        case Qt.Key_PageDown:
            moveCurrent(10 * viewColumns, extend); event.accepted = true; return;
        case Qt.Key_PageUp:
            moveCurrent(-10 * viewColumns, extend); event.accepted = true; return;
        case Qt.Key_Return:
        case Qt.Key_Enter:
            activate(currentIndex); event.accepted = true; return;
        case Qt.Key_Backspace:
            goUp(); event.accepted = true; return;
        case Qt.Key_Escape:
            clearSelection(); event.accepted = true; return;
        case Qt.Key_Menu:
            requestContextMenu(); event.accepted = true; return;
        }

        // Type-ahead. Modifier-free printable text jumps to the next match,
        // continuing the current prefix if the user is still typing.
        if (event.text.length > 0 && event.text.charCodeAt(0) >= 0x20
            && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))) {
            typeAhead.append(event.text);
            event.accepted = true;
        }
    }

    QtObject {
        id: typeAhead

        property string prefix: ""

        function append(text) {
            prefix += text;
            resetTimer.restart();
            const from = prefix.length === text.length ? root.currentIndex + 1 : root.currentIndex;
            const row = files.findByPrefix(prefix, Math.max(0, from));
            if (row >= 0)
                root.setCurrent(row, false);
        }
    }

    Timer {
        id: resetTimer
        interval: 900
        onTriggered: typeAhead.prefix = ""
    }

    // ---- the view itself --------------------------------------------------

    Loader {
        id: viewLoader

        anchors.fill: parent
        focus: true
        sourceComponent: root.viewMode === "icon" ? iconViewComponent : listViewComponent
    }

    Component {
        id: listViewComponent
        FileListView { tab: root; currentIndex: root.currentIndex }
    }

    Component {
        id: iconViewComponent
        FileIconView { tab: root; currentIndex: root.currentIndex }
    }

    // Nautilus's Network empty state — without it, an empty network view is
    // indistinguishable from a broken one.
    Column {
        anchors.centerIn: parent
        spacing: 12
        visible: root.viewingNetwork && files.count === 0

        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            source: Colors.tint("image://fileicon/network-server", Colors.textDim)
            sourceSize: Qt.size(96, 96)
            opacity: 0.6
        }

        Text {
            textFormat: Text.PlainText
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("No Known Connections")
            color: Colors.text
            font.pixelSize: Colors.sp(20)
            font.bold: true
        }

        Text {
            textFormat: Text.PlainText
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Enter an address to connect to a network location.")
            color: Colors.textDim
            font.pixelSize: Colors.sp(13)
        }
    }
}
