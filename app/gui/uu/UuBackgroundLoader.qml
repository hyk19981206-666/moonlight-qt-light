pragma ComponentBehavior: Bound
import QtQuick

import ImageUtils 1.0
import StreamingPreferences 1.0

// Moonlight 原生封面背景图引擎（完整支持摄影、动漫、Bing 每日壁纸/自定义 API、本地图片、无背景与 7 天缓存自动刷新；
// 无网或失败且无有效缓存时将 currentImageUrl 置空以优雅回退封面深海矢量渐变，绝不显示 gura.png）。
Item {
    id: root

    visible: false
    width: 0
    height: 0

    property string currentImageUrl: ""
    property bool loading: false
    property bool fetchPending: false
    property string lastError: ""
    property bool autoLoadOnCompleted: true
    property bool autoRefreshOnFirstCacheHit: false
    property int deferredRefreshDelayMs: 1000
    property string settingsCategory: "UuBackgroundLoader"

    property string preparedExportSource: ""
    property string cachedImagePath: ""
    property string cachedSourceKey: ""
    property real lastRefreshTime: 0
    property string displayedCachePath: ""

    property int generation: 0
    property string selectedKey: ""
    property bool selectionApplied: false
    property bool pendingForce: false
    property bool pendingSelectionChange: false
    property bool requestInteractive: false
    property bool automaticErrorReported: false
    property bool networkBackgroundInitialized: false

    readonly property bool isNetworkSource:
        StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_LOCAL &&
        StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_NONE
    readonly property bool hasImage: currentImageUrl !== ""

    // sourceKey is a stable token. Custom URLs are hashed before leaving the loader.
    signal backgroundError(string errorMessage, string provider, string stage,
                           int generation, string sourceKey, bool interactive)
    signal localBackgroundInvalid(string errorMessage)
    signal saveCompleted(bool success, string message)

    Timer {
        id: loadNewImageTimer
        interval: Math.max(0, root.deferredRefreshDelayMs)
        repeat: false
        onTriggered: root.getBackgroundImage(false)
    }

    ImageUtils {
        id: imageUtils
        onBackgroundReadyForSource: function(filePath, generation, sourceKey) {
            root.handleImageResponse(filePath, generation, sourceKey)
        }
        onBackgroundFailedForSource: function(stage, message, generation, sourceKey) {
            root.handleImageError(stage, message, generation, sourceKey)
        }
        onSaveCompleted: function(success, message) {
            root.saveCompleted(success, message)
        }
    }

    Connections {
        target: StreamingPreferences
        function onBackgroundConfigurationChanged() {
            root.reloadFromPreferences(false)
        }
        function onBackgroundSetupCompletedChanged() {
            root.reloadFromPreferences(false)
        }
    }

    Component.onCompleted: {
        if (root.autoLoadOnCompleted) {
            root.reloadFromPreferences(false)
            root.applyPendingReload()
        }
    }

    Component.onDestruction: {
        imageUtils.cancelBackgroundFetch()
        imageUtils.cancelBackgroundExport()
    }

    function usesNetworkSource() {
        return StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_LOCAL &&
               StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_NONE
    }

    function configuredCacheKey() {
        switch (StreamingPreferences.backgroundSource) {
        case StreamingPreferences.BGS_PHOTOGRAPHY:
            return "photography:picsum"
        case StreamingPreferences.BGS_ANIME:
            return "anime:pipw-reviewed-v1:pc"
        case StreamingPreferences.BGS_API: {
            const apiUrl = StreamingPreferences.backgroundImageApi.trim()
            return apiUrl === ""
                   ? "photography:picsum"
                   : (imageUtils.isPipwSource(apiUrl) ? "pipw-reviewed-v1:" : "api:") + apiUrl
        }
        case StreamingPreferences.BGS_LOCAL:
            return "local:" + StreamingPreferences.backgroundImageLocalPath
        case StreamingPreferences.BGS_NONE:
            return "none"
        default:
            return "photography:picsum"
        }
    }

    function configuredNetworkUrl() {
        switch (StreamingPreferences.backgroundSource) {
        case StreamingPreferences.BGS_PHOTOGRAPHY:
            return "https://picsum.photos/1920/1080?random=" + Date.now()
        case StreamingPreferences.BGS_API: {
            const apiUrl = StreamingPreferences.backgroundImageApi.trim()
            return apiUrl === ""
                   ? "https://picsum.photos/1920/1080?random=" + Date.now()
                   : apiUrl
        }
        case StreamingPreferences.BGS_ANIME:
            return "https://img-api.pipw.top"
        default:
            return ""
        }
    }

    function currentSelectionKey() {
        return StreamingPreferences.backgroundSetupCompleted ? configuredCacheKey() : ""
    }

    function validCache(path, requestUrl) {
        return path !== "" && imageUtils.isDecodableBackground(path) &&
               (!imageUtils.isPipwSource(requestUrl) || imageUtils.isReviewedBackground(path, requestUrl))
    }

    function showCache(path) {
        root.displayedCachePath = path
        root.currentImageUrl = imageUtils.localFileUrl(path)
    }

    function cancelFetch() {
        ++root.generation
        loadNewImageTimer.stop()
        imageUtils.cancelBackgroundFetch()
        root.fetchPending = false
        root.loading = false
    }

    function reloadFromPreferences(forceRefresh) {
        const key = currentSelectionKey()
        if (key !== root.selectedKey) {
            root.pendingSelectionChange = root.pendingSelectionChange || root.selectionApplied
            root.selectionApplied = false
            cancelFetch()
            root.selectedKey = key
            root.displayedCachePath = ""
            root.currentImageUrl = ""
            root.lastError = ""
            root.automaticErrorReported = false
        }
        root.pendingForce = root.pendingForce || forceRefresh === true
        Qt.callLater(root.applyPendingReload)
    }

    function applyPendingReload() {
        const force = root.pendingForce
        const interactive = force || root.pendingSelectionChange
        root.pendingForce = false
        root.pendingSelectionChange = false
        if (root.selectionApplied) {
            if (force)
                getBackgroundImage(true)
            return
        }
        root.selectionApplied = true
        root.requestInteractive = interactive
        if (root.selectedKey === "" || StreamingPreferences.backgroundSource === StreamingPreferences.BGS_NONE)
            return

        if (!usesNetworkSource()) {
            const localUrl = StreamingPreferences.backgroundImageLocalPath
            const error = imageUtils.validateLocalBackgroundImage(localUrl)
            if (localUrl !== "" && error === "") {
                root.currentImageUrl = imageUtils.localFileUrl(localUrl)
            } else if (error !== "") {
                root.lastError = error
                root.localBackgroundInvalid(error)
            }
            return
        }

        const key = root.selectedKey
        const requestUrl = configuredNetworkUrl()
        const firstNetworkLoad = !root.networkBackgroundInitialized
        root.networkBackgroundInitialized = true
        let record = imageUtils.readBackgroundCache(root.settingsCategory)
        if (record.sourceKey !== key || !validCache(record.path, requestUrl)) {
            const legacy = imageUtils.readBackgroundCache("")
            record = legacy.sourceKey === key && validCache(legacy.path, requestUrl) ? legacy : null
            if (record) {
                showCache(record.path)
                if (!imageUtils.writeBackgroundCache(root.settingsCategory, record.path, key,
                                                     record.refreshedAt, true)) {
                    reportBackgroundError("cache-write", qsTr("Unable to save the background cache settings"),
                                          interactive)
                }
            }
        }

        root.cachedImagePath = record ? record.path : ""
        root.cachedSourceKey = record ? record.sourceKey : ""
        root.lastRefreshTime = record ? record.refreshedAt : 0
        if (record)
            showCache(record.path)

        if (force || !record) {
            getBackgroundImage(interactive)
        } else {
            const oneWeek = 7 * 24 * 60 * 60 * 1000
            if (record.refreshedAt <= 0 || Date.now() - record.refreshedAt > oneWeek ||
                (firstNetworkLoad && root.autoRefreshOnFirstCacheHit))
                loadNewImageTimer.start()
        }
    }

    function refreshNow() {
        reloadFromPreferences(true)
    }

    function getBackgroundImage(interactive) {
        const requestUrl = configuredNetworkUrl()
        if (requestUrl === "" || root.selectedKey !== currentSelectionKey())
            return
        loadNewImageTimer.stop()
        if (root.fetchPending) {
            root.requestInteractive = root.requestInteractive || interactive
            return
        }

        root.loading = true
        root.fetchPending = true
        root.requestInteractive = interactive
        root.lastError = ""
        ++root.generation
        imageUtils.fetchBackgroundForSource(requestUrl, root.generation, root.selectedKey)
    }

    function acceptsResult(requestGeneration, key) {
        return root.fetchPending && requestGeneration === root.generation &&
               key === root.selectedKey && key === currentSelectionKey()
    }

    function handleImageResponse(cachePath, requestGeneration, key) {
        if (!acceptsResult(requestGeneration, key))
            return

        const now = Date.now()
        if (!imageUtils.writeBackgroundCache(root.settingsCategory, cachePath, key, now, false)) {
            handleImageError("cache-write", qsTr("Unable to save the background cache settings"),
                             requestGeneration, key)
            return
        }

        root.fetchPending = false
        root.loading = false
        root.cachedImagePath = cachePath
        root.cachedSourceKey = key
        root.lastRefreshTime = now
        root.lastError = ""
        root.automaticErrorReported = false
        showCache(cachePath)
    }

    function handleImageError(stage, message, requestGeneration, key) {
        if (!acceptsResult(requestGeneration, key))
            return
        root.fetchPending = false
        root.loading = false
        if (!validCache(root.displayedCachePath, configuredNetworkUrl())) {
            root.displayedCachePath = ""
            root.currentImageUrl = ""
        }
        reportBackgroundError(stage, message, root.requestInteractive)
    }

    function reportBackgroundError(stage, message, interactive) {
        root.lastError = message
        if (!interactive && root.automaticErrorReported)
            return
        if (!interactive)
            root.automaticErrorReported = true
        root.backgroundError(message, imageUtils.backgroundProvider(configuredNetworkUrl()), stage,
                             root.generation, imageUtils.backgroundSourceToken(root.selectedKey), interactive)
    }

    // The cover owns the Image item. Report its error only for the still-current URL and generation.
    function reportPresentationError(imageUrl, imageGeneration) {
        if (!imageUrl || imageUrl.toString() !== root.currentImageUrl ||
            imageGeneration !== root.generation || !usesNetworkSource())
            return
        root.displayedCachePath = ""
        root.currentImageUrl = ""
        reportBackgroundError("presentation", qsTr("Unable to display the background image"),
                              root.requestInteractive)
    }

    function validateLocalBackgroundImage(fileUrl) {
        return imageUtils.validateLocalBackgroundImage(fileUrl)
    }

    function prepareBackgroundExport() {
        if (root.currentImageUrl === "") {
            return false
        }
        root.preparedExportSource = ""
        if (!imageUtils.prepareBackgroundExport(root.currentImageUrl))
            return false
        root.preparedExportSource = root.currentImageUrl
        return true
    }

    function cancelBackgroundExport() {
        root.preparedExportSource = ""
        imageUtils.cancelBackgroundExport()
    }

    function backgroundExportUrl() {
        return imageUtils.backgroundExportUrl(root.currentImageUrl)
    }

    function backgroundExportDirectory() {
        return imageUtils.backgroundExportDirectory()
    }

    function saveCurrentWallpaper(fileUrl) {
        const source = root.preparedExportSource || root.currentImageUrl
        if (!source || !fileUrl || fileUrl.toString() === "") {
            cancelBackgroundExport()
            root.saveCompleted(false, qsTr("当前没有可保存的壁纸"))
            return false
        }
        if (!root.preparedExportSource && !imageUtils.prepareBackgroundExport(source))
            return false
        root.preparedExportSource = ""
        imageUtils.saveImageToFile(source, fileUrl)
        return true
    }
}
