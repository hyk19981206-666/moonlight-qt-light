#pragma once

#include "backend/nvcomputer.h"
#include "protocol/file_mapping_client.h"
#include "streaming/uploadcompanion/companionhostsettings.h"
#include "streaming/uploadcompanion/uploadcompanionclient.h"
#include "streaming/uploadcompanion/uploadqueueengine.h"

#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <functional>
#include <memory>

class ComputerManager;

class FileTransferController : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QString hostUuid READ hostUuid NOTIFY hostChanged)
    Q_PROPERTY(QString hostName READ hostName NOTIFY hostChanged)
    Q_PROPERTY(QString localHostName READ localHostName CONSTANT)
    Q_PROPERTY(bool windowOpen READ windowOpen WRITE setWindowOpen NOTIFY windowOpenChanged)
    Q_PROPERTY(QString mountSnapshotPath READ mountSnapshotPath NOTIFY hostChanged)

    // Remote state
    Q_PROPERTY(QString remoteStatus READ remoteStatus NOTIFY remoteStateChanged)
    Q_PROPERTY(bool remoteBusy READ remoteBusy NOTIFY remoteStateChanged)
    Q_PROPERTY(bool remoteReady READ remoteReady NOTIFY remoteStateChanged)
    Q_PROPERTY(QString remoteStatusTitle READ remoteStatusTitle NOTIFY remoteStateChanged)
    Q_PROPERTY(QString remoteGuideMessage READ remoteGuideMessage NOTIFY remoteStateChanged)
    Q_PROPERTY(QString remoteCurrentMappingId READ remoteCurrentMappingId NOTIFY remoteListingChanged)
    Q_PROPERTY(QString remoteCurrentMappingName READ remoteCurrentMappingName NOTIFY remoteListingChanged)
    Q_PROPERTY(QString remoteCurrentPath READ remoteCurrentPath NOTIFY remoteListingChanged)
    Q_PROPERTY(QString remoteDisplayPath READ remoteDisplayPath NOTIFY remoteListingChanged)
    Q_PROPERTY(QVariantList remotePathOptions READ remotePathOptions NOTIFY remoteListingChanged)
    Q_PROPERTY(bool remoteCanGoBack READ remoteCanGoBack NOTIFY remoteListingChanged)
    Q_PROPERTY(bool remoteCanGoUp READ remoteCanGoUp NOTIFY remoteListingChanged)
    Q_PROPERTY(QVariantList remoteEntries READ remoteEntries NOTIFY remoteListingChanged)
    Q_PROPERTY(QStringList selectedRemoteKeys READ selectedRemoteKeys NOTIFY remoteSelectionChanged)
    Q_PROPERTY(int selectedRemoteCount READ selectedRemoteCount NOTIFY remoteSelectionChanged)

    // Local state
    Q_PROPERTY(QString localCurrentPath READ localCurrentPath NOTIFY localListingChanged)
    Q_PROPERTY(QString localDisplayPath READ localDisplayPath NOTIFY localListingChanged)
    Q_PROPERTY(QVariantList localPathOptions READ localPathOptions NOTIFY localListingChanged)
    Q_PROPERTY(bool localCanGoBack READ localCanGoBack NOTIFY localListingChanged)
    Q_PROPERTY(bool localCanGoUp READ localCanGoUp NOTIFY localListingChanged)
    Q_PROPERTY(bool localCanCreateFolder READ localCanCreateFolder NOTIFY localListingChanged)
    Q_PROPERTY(QVariantList localEntries READ localEntries NOTIFY localListingChanged)
    Q_PROPERTY(QStringList selectedLocalPaths READ selectedLocalPaths NOTIFY localSelectionChanged)
    Q_PROPERTY(int selectedLocalCount READ selectedLocalCount NOTIFY localSelectionChanged)

    // Transfer queue state
    Q_PROPERTY(QVariantList transfers READ transfers NOTIFY transfersChanged)
    Q_PROPERTY(int completedTransferCount READ completedTransferCount NOTIFY transfersChanged)
    Q_PROPERTY(int activeTransferCount READ activeTransferCount NOTIFY transfersChanged)
    Q_PROPERTY(bool hasActiveTransfers READ hasActiveTransfers NOTIFY transfersChanged)
    Q_PROPERTY(bool hasFinishedTransfers READ hasFinishedTransfers NOTIFY transfersChanged)

    // Upload companion & bidirectional write capability state
    Q_PROPERTY(QString companionStatus READ companionStatus NOTIFY companionStateChanged)
    Q_PROPERTY(bool companionBusy READ companionBusy NOTIFY companionStateChanged)
    Q_PROPERTY(bool companionReady READ companionReady NOTIFY companionStateChanged)
    Q_PROPERTY(QString companionStatusTitle READ companionStatusTitle NOTIFY companionStateChanged)
    Q_PROPERTY(QString companionStatusMessage READ companionStatusMessage NOTIFY companionStateChanged)
    Q_PROPERTY(QStringList writableMappingIds READ writableMappingIds NOTIFY companionStateChanged)
    Q_PROPERTY(bool currentRemoteWritable READ currentRemoteWritable NOTIFY companionStateChanged)
    Q_PROPERTY(bool canUpload READ canUpload NOTIFY companionStateChanged)
    Q_PROPERTY(bool remoteCanCreateFolder READ remoteCanCreateFolder NOTIFY companionStateChanged)
    Q_PROPERTY(int companionPort READ companionPort NOTIFY companionStateChanged)
    Q_PROPERTY(int companionWanPort READ companionWanPort NOTIFY companionStateChanged)
    Q_PROPERTY(bool companionEnabled READ companionEnabled NOTIFY companionStateChanged)
    Q_PROPERTY(QString companionEndpointDisplay READ companionEndpointDisplay NOTIFY companionStateChanged)
    Q_PROPERTY(bool remoteListRefreshPending READ remoteListRefreshPending NOTIFY companionStateChanged)

    // Dynamic read-only / upload honesty boundary (compatible with RC3 assertions)
    Q_PROPERTY(bool uploadSupported READ uploadSupported NOTIFY companionStateChanged)
    Q_PROPERTY(bool remoteReadOnly READ remoteReadOnly NOTIFY companionStateChanged)
    Q_PROPERTY(QString uploadUnsupportedMessage READ uploadUnsupportedMessage NOTIFY companionStateChanged)
    Q_PROPERTY(QString lastNoticeMessage READ lastNoticeMessage NOTIFY noticeChanged)
    Q_PROPERTY(QString lastNoticeKind READ lastNoticeKind NOTIFY noticeChanged)

public:
    static constexpr quint32 kDownloadChunkBytes = 256 * 1024;

    struct HostSnapshot {
        bool found = false;
        bool online = false;
        bool paired = false;
        QString uuid;
        QString name;
        NvComputer computer;
    };

    using HostLookupFn = std::function<HostSnapshot(const QString& hostUuid)>;
    using ClientFactoryFn = std::function<FileMapping::ProtocolClientPtr(const NvComputer&)>;
    using CompanionIdentityProviderFn = std::function<UploadCompanion::CompanionClientIdentity()>;

#ifndef MOONLIGHT_FILE_TRANSFER_NO_PRODUCTION_DEFAULTS
    explicit FileTransferController(ComputerManager* computerManager,
                                    QObject* parent = nullptr);
    explicit FileTransferController(ComputerManager* computerManager,
                                    ClientFactoryFn clientFactory,
                                    QObject* parent = nullptr);
#endif

    explicit FileTransferController(HostLookupFn hostLookup,
                                    ClientFactoryFn clientFactory,
                                    QObject* parent = nullptr);
    explicit FileTransferController(HostLookupFn hostLookup,
                                    ClientFactoryFn clientFactory,
                                    UploadCompanion::UploadCompanionClientFactory uploadClientFactory,
                                    QString companionSettingsIniPath = QString(),
                                    QObject* parent = nullptr);
    ~FileTransferController() override;

    void setTimeoutMs(int timeoutMs);
    int timeoutMs() const { return m_TimeoutMs; }

    void setUploadCompanionClientFactory(UploadCompanion::UploadCompanionClientFactory factory);
    void setCompanionClientIdentityProvider(CompanionIdentityProviderFn provider);
    void setCompanionSettingsIniPath(const QString& iniFilePath);
    void setCompanionProbeOptions(const UploadCompanion::ProbeOptions& autoOptions,
                                  const UploadCompanion::ProbeOptions& manualOptions);
    void setUploadTaskChunkOptions(quint32 maxChunkBytesOverride, int maxVerifyAttempts = 2);

    QString hostUuid() const { return m_HostUuid; }
    QString hostName() const { return m_HostName; }
    QString localHostName() const { return m_LocalHostName; }
    bool windowOpen() const { return m_WindowOpen; }
    void setWindowOpen(bool open);
    QString mountSnapshotPath() const { return m_MountSnapshotPath; }

    QString remoteStatus() const { return m_RemoteStatus; }
    bool remoteBusy() const { return m_RemoteBusy; }
    bool remoteReady() const { return m_RemoteStatus == QStringLiteral("ready"); }
    QString remoteStatusTitle() const { return m_RemoteStatusTitle; }
    QString remoteGuideMessage() const { return m_RemoteGuideMessage; }
    QString remoteCurrentMappingId() const { return m_RemoteCurrentMappingId; }
    QString remoteCurrentMappingName() const { return m_RemoteCurrentMappingName; }
    QString remoteCurrentPath() const { return m_RemoteCurrentPath; }
    QString remoteDisplayPath() const { return m_RemoteDisplayPath; }
    QVariantList remotePathOptions() const { return m_RemotePathOptions; }
    bool remoteCanGoBack() const { return !m_RemoteHistory.isEmpty(); }
    bool remoteCanGoUp() const { return !m_RemoteCurrentMappingId.isEmpty(); }
    QVariantList remoteEntries() const { return m_RemoteEntries; }
    QStringList selectedRemoteKeys() const { return m_SelectedRemoteKeys; }
    int selectedRemoteCount() const { return m_SelectedRemoteKeys.size(); }

    QString localCurrentPath() const { return m_LocalCurrentPath; }
    QString localDisplayPath() const { return m_LocalDisplayPath; }
    QVariantList localPathOptions() const { return m_LocalPathOptions; }
    bool localCanGoBack() const { return !m_LocalHistory.isEmpty(); }
    bool localCanGoUp() const { return !m_LocalCurrentPath.isEmpty(); }
    bool localCanCreateFolder() const { return !m_LocalCurrentPath.isEmpty(); }
    QVariantList localEntries() const { return m_LocalEntries; }
    QStringList selectedLocalPaths() const { return m_SelectedLocalPaths; }
    int selectedLocalCount() const { return m_SelectedLocalPaths.size(); }

    QVariantList transfers() const;
    int completedTransferCount() const;
    int activeTransferCount() const;
    bool hasActiveTransfers() const { return activeTransferCount() > 0; }
    bool hasFinishedTransfers() const;

    QString companionStatus() const;
    bool companionBusy() const { return m_CompanionProbeState == CompanionProbeState::Probing; }
    bool companionReady() const { return m_CompanionProbeState == CompanionProbeState::Ready; }
    QString companionStatusTitle() const;
    QString companionStatusMessage() const;
    QStringList writableMappingIds() const { return m_WritableMappingIds; }
    bool currentRemoteWritable() const;
    bool canUpload() const;
    bool remoteCanCreateFolder() const { return currentRemoteWritable(); }
    int companionPort() const { return static_cast<int>(m_CompanionHostConfig.port); }
    int companionWanPort() const { return static_cast<int>(m_CompanionHostConfig.wanPort); }
    bool companionEnabled() const { return m_CompanionHostConfig.enabled; }
    QString companionEndpointDisplay() const;
    bool remoteListRefreshPending() const { return m_RemoteListRefreshPending; }

    bool uploadSupported() const { return companionReady(); }
    bool remoteReadOnly() const { return !currentRemoteWritable(); }
    QString uploadUnsupportedMessage() const;
    QString lastNoticeMessage() const { return m_LastNoticeMessage; }
    QString lastNoticeKind() const { return m_LastNoticeKind; }

    // Remote browsing & session lifecycle
    Q_INVOKABLE void openForHost(const QString& hostUuid, const QString& hostName = QString());
    Q_INVOKABLE void retryRemoteConnection();
    Q_INVOKABLE void listRemote(const QString& mappingId, const QString& path = QString());
    Q_INVOKABLE void openRemoteEntry(const QString& entryKey);
    Q_INVOKABLE void goRemoteBack();
    Q_INVOKABLE void goRemoteUp();
    Q_INVOKABLE void refreshRemote();
    Q_INVOKABLE void navigateRemotePathOption(int index);
    Q_INVOKABLE void toggleRemoteSelection(const QString& entryKey);
    Q_INVOKABLE void setRemoteSelection(const QStringList& entryKeys);
    Q_INVOKABLE void selectAllRemote(bool selected);
    Q_INVOKABLE void clearRemoteSelection();

    // Local browsing & actions
    Q_INVOKABLE void navigateLocal(const QString& path);
    Q_INVOKABLE void openLocalEntry(const QString& path);
    Q_INVOKABLE void goLocalBack();
    Q_INVOKABLE void goLocalUp();
    Q_INVOKABLE void refreshLocal();
    Q_INVOKABLE void navigateLocalPathOption(int index);
    Q_INVOKABLE bool createLocalFolder(const QString& folderName);
    Q_INVOKABLE bool openInLocalExplorer(const QString& path = QString());
    Q_INVOKABLE void toggleLocalSelection(const QString& path);
    Q_INVOKABLE void selectAllLocal(bool selected);
    Q_INVOKABLE void clearLocalSelection();

    // Download queue (Remote -> Local)
    Q_INVOKABLE bool downloadSelectedToCurrentLocal();
    Q_INVOKABLE bool downloadEntriesTo(const QStringList& entryKeys, const QString& targetDir);
    Q_INVOKABLE void cancelTransfer(const QString& transferId);
    Q_INVOKABLE void cancelAllTransfers();
    Q_INVOKABLE void clearFinishedTransfers();
    Q_INVOKABLE bool openTransferDestination(const QString& transferId);

    // Bidirectional upload & companion management (Local -> Remote via Upload Companion)
    Q_INVOKABLE void retryCompanionProbe();
    Q_INVOKABLE bool saveCompanionHostConfig(int port, int wanPort = 0, bool enabled = true);
    Q_INVOKABLE bool createRemoteFolder(const QString& folderName,
                                        const QString& onConflict = QStringLiteral("rename"));
    Q_INVOKABLE bool requestUploadSelected();
    Q_INVOKABLE bool uploadLocalPaths(const QStringList& localPaths);
    Q_INVOKABLE bool isMappingWritable(const QString& mappingId) const;

    Q_INVOKABLE void closeWindow();
    void shutdownWorkers();

    static QString formatByteSize(qint64 bytes);
    static QString normalizeRemotePath(const QString& path);
    static QString resolveUniqueDestinationPath(const QString& directoryPath,
                                                const QString& rawName,
                                                bool isDirectory);

signals:
    void hostChanged();
    void windowOpenChanged();
    void remoteStateChanged();
    void remoteListingChanged();
    void remoteSelectionChanged();
    void localListingChanged();
    void localSelectionChanged();
    void transfersChanged();
    void noticeChanged();
    void companionStateChanged();
    void uploadRejected(const QString& reason);
    void remoteFolderCreated(const QString& mappingId, const QString& remotePath);
    void remoteFolderCreateFailed(const QString& reason);

private:
    enum class CompanionProbeState {
        Idle = 0,
        Probing,
        Ready,
        NotDetected,
        AuthFailed,
        VersionUnsupported
    };

    struct RemoteLocation {
        QString mappingId;
        QString path;
    };

    struct RemoteEntryRecord {
        QString entryKey;
        QString mappingId;
        QString path;
        QString name;
        bool isDirectory = false;
        bool isMappingRoot = false;
        quint64 size = 0;
        QDateTime modifiedAt;
        QString mode;
    };

    struct TransferRecord {
        QString id;
        QString direction = QStringLiteral("download"); // "download" | "upload"
        quint64 generation = 0;
        NvComputer computer;
        QString mappingId;
        QString mappingName;
        QString remotePath;
        QString remoteParentPath;
        QString name;
        QString actualTargetName;
        bool isDirectory = false;
        quint64 knownSize = 0;
        QString targetDir;
        QString sourcePath;
        QString destinationPath;
        QString destinationDir;
        QString status; // queued, downloading, uploading, completed, pending_verify, cancelling, cancelled, failed, skipped
        QString errorMessage;
        QString skipSummary;
        int skippedCount = 0;
        bool refreshPending = false;
        qint64 bytesTransferred = 0;
        qint64 totalBytes = 0;
        int filesCompleted = 0;
        int filesTotal = 0;
        bool cancelRequested = false;
        std::shared_ptr<std::atomic_bool> cancelFlag;
    };

    class BrowseWorker;
    class DownloadWorker;
    class CompanionProbeWorker;
    class UploadWorker;

    void initLocalDefaults();
    void navigateLocalInternal(const QString& path, bool pushHistory);
    void setNotice(const QString& kind, const QString& message);
    void setRemoteState(const QString& status,
                        bool busy,
                        const QString& title,
                        const QString& guideMessage);
    void updateMountSnapshotPath();
    void rebuildRemotePathOptions();
    void rebuildLocalPathOptions();
    void applyRemoteMappingRoots();
    void applyRemoteDirectoryEntries(const QString& mappingId,
                                     const QString& path,
                                     const QList<FileMapping::RemoteEntry>& entries);
    void startRemoteConnect(quint64 generation, const NvComputer& computer);
    void startRemoteList(quint64 generation,
                         const QString& mappingId,
                         const QString& path,
                         bool pushHistory,
                         bool postUploadRefresh = false,
                         const QStringList& associatedTransferIds = {},
                         bool postMkdirRefresh = false,
                         const QString& createdRemotePath = QString());
    void startCompanionProbe(quint64 generation,
                             const NvComputer& computer,
                             const UploadCompanion::ProbeOptions& options);
    UploadCompanion::CompanionHostTarget buildCompanionTarget(quint64 generation,
                                                              const NvComputer& computer) const;
    UploadCompanion::CompanionClientIdentity resolveCompanionIdentity() const;
    void resetCompanionStateForHost(const QString& hostUuid);
    void applyCompanionProbeResult(quint64 generation,
                                   quint64 probeSeq,
                                   const UploadCompanion::CapabilityResponse& response);
    void updateUploadProgressOnUi(const UploadCompanion::UploadProgressSnapshot& snapshot);
    void finishUploadTaskOnUi(const QString& transferId,
                              quint64 generation,
                              const QString& mappingId,
                              const QString& remoteParentPath,
                              const UploadCompanion::UploadTaskResult& result);
    void schedulePostMutationRemoteRefresh(quint64 generation,
                                           const QString& mappingId,
                                           const QStringList& affectedParentDirs,
                                           const QStringList& associatedTransferIds,
                                           bool isMkdir = false,
                                           const QString& createdRemotePath = QString());
    void markTransfersRefreshPending(const QString& mappingId,
                                     const QString& parentPath,
                                     const QStringList& transferIds,
                                     bool pending);
    QString currentUploadBlockerReason() const;
    void refreshRemoteMappingRootWritability();
    QString mappingDisplayName(const QString& mappingId) const;
    const RemoteEntryRecord* findRemoteEntry(const QString& entryKey) const;
    void updateTransferProgressOnUi(const QString& transferId,
                                    const QString& status,
                                    const QString& errorMessage,
                                    qint64 bytesTransferred,
                                    qint64 totalBytes,
                                    int filesCompleted,
                                    int filesTotal,
                                    const QString& destinationPath,
                                    const QString& destinationDir);
    void notifyLocalRefreshIfNeeded(const QString& affectedDir);

    HostLookupFn m_HostLookup;
    ClientFactoryFn m_ClientFactory;
    UploadCompanion::UploadCompanionClientFactory m_UploadClientFactory;
    CompanionIdentityProviderFn m_CompanionIdentityProvider;
    std::unique_ptr<UploadCompanion::CompanionHostSettings> m_CompanionSettings;
    UploadCompanion::ProbeOptions m_AutoProbeOptions;
    UploadCompanion::ProbeOptions m_ManualProbeOptions = UploadCompanion::ProbeOptions::manualRetryDefaults();
    quint32 m_MaxUploadChunkOverride = 0;
    int m_MaxUploadVerifyAttempts = 2;
    int m_TimeoutMs = 8000;

    std::atomic<quint64> m_Generation{0};
    std::atomic<quint64> m_CompanionProbeSeq{0};
    bool m_HasActiveComputer = false;
    bool m_ActiveComputerPaired = false;
    NvComputer m_ActiveComputer;

    QString m_HostUuid;
    QString m_HostName;
    QString m_LocalHostName;
    bool m_WindowOpen = false;
    QString m_MountSnapshotPath;

    QString m_RemoteStatus = QStringLiteral("idle");
    bool m_RemoteBusy = false;
    QString m_RemoteStatusTitle;
    QString m_RemoteGuideMessage;
    QList<FileMapping::RemoteMapping> m_RemoteMappings;
    QString m_RemoteCurrentMappingId;
    QString m_RemoteCurrentPath;
    QString m_RemoteCurrentMappingName;
    QString m_RemoteDisplayPath = QStringLiteral("远端共享根目录");
    QVariantList m_RemotePathOptions;
    QList<RemoteLocation> m_RemoteHistory;
    QList<RemoteEntryRecord> m_RemoteEntryRecords;
    QVariantList m_RemoteEntries;
    QStringList m_SelectedRemoteKeys;

    QString m_LocalCurrentPath;
    QString m_LocalDisplayPath = QStringLiteral("此电脑");
    QVariantList m_LocalPathOptions;
    QStringList m_LocalHistory;
    QVariantList m_LocalEntries;
    QStringList m_SelectedLocalPaths;

    QList<TransferRecord> m_Transfers;
    quint64 m_NextTransferSeq = 1;

    QString m_LastNoticeMessage;
    QString m_LastNoticeKind = QStringLiteral("info");

    // Upload companion state
    CompanionProbeState m_CompanionProbeState = CompanionProbeState::Idle;
    QString m_CompanionProbeTitle;
    QString m_CompanionProbeMessage;
    UploadCompanion::CompanionHostConfig m_CompanionHostConfig;
    QStringList m_WritableMappingIds;
    quint32 m_CompanionMaxChunkBytes = UploadCompanion::kDefaultMaxChunkBytes;
    QString m_CompanionMappingRevision;
    QString m_CompanionSelectedHost;
    quint16 m_CompanionSelectedPort = 0;
    bool m_RemoteListRefreshPending = false;
    QSet<QString> m_InvalidatedRemoteDirs;

    UploadCompanion::UploadQueueEngine m_UploadEngine;
    std::unique_ptr<BrowseWorker> m_BrowseWorker;
    std::unique_ptr<DownloadWorker> m_DownloadWorker;
    std::unique_ptr<CompanionProbeWorker> m_CompanionProbeWorker;
    std::unique_ptr<UploadWorker> m_UploadWorker;
};
