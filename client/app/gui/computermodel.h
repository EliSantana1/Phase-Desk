#pragma once

#include "backend/computermanager.h"
#include "streaming/session.h"

#include <QAbstractListModel>
#include <QTimer>
#include <QHash>
#include <QVariantMap>
#include <QVector>

class ComputerModel : public QAbstractListModel
{
    Q_OBJECT

    /*
     * The range of a host card's opacity, in percent (6.0.0). Here, once, because three
     * places need it and must agree: the setter clamps to it, data() applies the default to
     * hosts that never set one, and the slider in StageBackgroundDialog is drawn from it.
     *
     * ⚠️ The floor is 70 — Marcello's call after trying it (18/09/2026); it was 60 at first.
     * The reason for having a floor at all is the text, not the card. The card never
     * disappears at any value — it keeps its border and its contents — but what the name and
     * the fields are read against is the card's own SCRIM, and the opacity thins that too:
     * the lower it goes, the more the moving waves behind cut across the host's name.
     */
    Q_PROPERTY(int stageOpacityMin READ stageOpacityMin CONSTANT)
    Q_PROPERTY(int stageOpacityDefault READ stageOpacityDefault CONSTANT)

    /*
     * Moves every time the rows change places (6.3.1). The list is sorted by name, so a host
     * renamed, discovered, removed or cloned for Tailscale shifts every row after it — and a
     * row number held across that names a different host. Anything that has to outlive a
     * single call (a wake, an update, a dialog left open) keeps the host's uuid instead, and
     * reads its row back through indexOfUuid() in a binding that also reads this, so the
     * binding re-runs exactly when the answer can have changed.
     */
    Q_PROPERTY(int layoutRevision READ layoutRevision NOTIFY layoutRevisionChanged)

    enum Roles
    {
        NameRole = Qt::UserRole,
        OnlineRole,
        PairedRole,
        BusyRole,
        WakeableRole,
        StatusUnknownRole,
        ServerSupportedRole,
        DetailsRole,
        AddressRole,
        GpuModelRole,
        IsTailscaleCloneRole,
        PhysicalAddressRole,
        TailscaleAddressRole,
        HasTailscaleRole,
        TailscaleActiveRole,
        ProfileCountRole,
        ActiveProfileSlotRole,
        ActiveProfileNameRole,
        StageImageRole,
        StageOpacityRole,
        AsleepRole,         // put to sleep by this client, not polled until Wake (6.2.0)
        PyroWaveTestRole,   // 0 no PyroWave · 1 PyroWave, host too old for the test · 2 testable (7.0.0)
        VirtualDisplayRole, // the host can create a virtual display for a session
        VirtualDisplayReasonRole, // why it can't ("linux-driver-not-built", …; "" unknown)
        VirtualDisplayDetailRole, // what goes with the reason (the host's kernel release)
        HostUpdateRole,     // Phase Desk Host there can update itself to this version ("" none or ignored)
        UuidRole
    };

public:
    explicit ComputerModel(QObject* object = nullptr);

    static constexpr int StageOpacityMin     = 70;
    // Where every host starts — an existing one on its first 6.0.0 launch and a new one
    // alike, because both arrive with stageOpacity 0 (Marcello, 18/09/2026: 88, then 85, then 90).
    static constexpr int StageOpacityDefault = 90;
    int stageOpacityMin() const     { return StageOpacityMin; }
    int stageOpacityDefault() const { return StageOpacityDefault; }
    int layoutRevision() const      { return m_LayoutRevision; }

    // Must be called before any QAbstractListModel functions
    Q_INVOKABLE void initialize(ComputerManager* computerManager);

    QVariant data(const QModelIndex &index, int role) const override;

    int rowCount(const QModelIndex &parent) const override;

    virtual QHash<int, QByteArray> roleNames() const override;

    /** The host at this row, as something that stays true when the rows move. "" if none. */
    Q_INVOKABLE QString uuidAt(int computerIndex) const;
    /** The row this host occupies now, or -1 once it is gone. See layoutRevision. */
    Q_INVOKABLE int indexOfUuid(const QString& uuid) const;

    // One map per computer with what the Computers page draws, read straight from the model
    // (no delegates). The details text is left out: it is built only when asked (detailsAt).
    Q_INVOKABLE QVariantList records() const;
    Q_INVOKABLE QString detailsAt(int computerIndex) const;

    Q_INVOKABLE void deleteComputer(int computerIndex);
    void deleteComputer(QString uuid);

    Q_INVOKABLE QString generatePinString();

    Q_INVOKABLE void pairComputer(int computerIndex, QString pin);
    // Phase Desk: End Session — asks the host to close its running session.
    Q_INVOKABLE void quitRunningApp(int computerIndex);

    Q_INVOKABLE void testConnectionForComputer(int computerIndex);

    Q_INVOKABLE void wakeComputer(int computerIndex);

    void renameComputer(QString uuid, QString name);
    Q_INVOKABLE void renameComputer(int computerIndex, QString name);


    // The host's session idle timeout (Phase Desk Host). setMinutes >= 0 also sets it.
    // Answers with idleTimeoutReceived(uuid, ok, minutes, canChange, error).
    Q_INVOKABLE void requestIdleTimeout(int computerIndex, int setMinutes = -1);

    // Phase Desk Host on that computer has an update (HostUpdateRole): ask it to install it
    // (answers with hostUpdateResult), or ignore that version for good on this device.
    Q_INVOKABLE void requestHostUpdate(int computerIndex);
    // Stop Phase Desk Host on that computer (answers with hostStopResult).
    Q_INVOKABLE void requestStopHost(int computerIndex);
    Q_INVOKABLE void ignoreHostUpdate(int computerIndex);
    // The host's recent connections (Phase Desk Host). Answers with
    // connectionLogReceived(uuid, ok, enabled, entries, error).
    Q_INVOKABLE void requestConnectionLog(int computerIndex);


    /**
     * Wake-on-LAN (8.1.0, issue #45): { reported, extra } as "AA:BB:CC:DD:EE:FF" strings, empty
     * when unknown / not set. "reported" is the MAC /serverinfo gave — the card the host
     * streams on — and "extra" one the user added for another card of the same PC.
     */
    Q_INVOKABLE QVariantMap hostWakeMacs(int computerIndex) const;

    // Phase Desk: per-PC network choice ("Connect Using").
    // [{ address, port, label, active, isDefault, chosen }] for every network the host is known on.
    Q_INVOKABLE QVariantList networkChoices(int computerIndex) const;
    // Connect over this address for the rest of this run; empty address = automatic.
    Q_INVOKABLE void useNetwork(int computerIndex, QString address, int port);
    // Make this address the host's default network; empty address = automatic.
    Q_INVOKABLE void setDefaultNetwork(int computerIndex, QString address, int port);
    // "Local Network", "ZeroTier", "Tailscale", "IPv6" or "Other Network" for an address,
    // from the network card of this computer that reaches it.
    Q_INVOKABLE QString networkLabel(QString address) const;
    Q_INVOKABLE QString defaultNetworkAddress(int computerIndex) const;
    // The host's web interface address, or empty when no address is known yet.
    Q_INVOKABLE QString webInterfaceUrl(int computerIndex) const;
    /**
     * Sets the extra MAC from what the user typed: twelve hex digits, with or without ':' '-'
     * or '.' between them; empty clears it. False (and nothing stored) when it is not a MAC,
     * or is all zeros or a multicast address, which no card has.
     */
    Q_INVOKABLE bool setHostWakeMac(int computerIndex, const QString& text);

    // The codec Automatic found for this host (backend/codectest.h), one line per kind of
    // stream tested; empty when it was never tested.
    Q_INVOKABLE QString codecTestSummary(int computerIndex) const;
    // "Test Codecs Again": every result for the host goes, and its next stream tests again.
    Q_INVOKABLE void retestCodecs(int computerIndex);

    // NvComputer::heldAsleep: this client put the host to sleep and has not woken it since.
    bool heldAsleep(int computerIndex) const;

    // Wired link speed of the interface that actually routes to this host — the value the
    // host is asked to match. Returns {status, mbps, adapter, reason, usable}; `usable` is
    // false whenever the path is Wi-Fi, a tunnel, or the adapter reports no rate, and
    // `reason` is written for the UI so the feature is never inert without saying why.
    // Answered with localLinkReady(uuid, result), off the UI thread.
    Q_INVOKABLE void probeLocalLinkAsync(int computerIndex);

    // ── Per-host streaming profiles (StreamLight 4.0.0) ──────────────────────
    Q_INVOKABLE int hostProfileCount(int computerIndex) const;
    Q_INVOKABLE int hostActiveProfile(int computerIndex) const;       // slot, or -1
    Q_INVOKABLE void setHostActiveProfile(int computerIndex, int slot);
    Q_INVOKABLE QString hostProfileName(int computerIndex, int slot) const;
    Q_INVOKABLE void setHostProfileName(int computerIndex, int slot, const QString& name);
    Q_INVOKABLE QVariantMap hostProfileSettings(int computerIndex, int slot) const;
    Q_INVOKABLE void setHostProfileSettings(int computerIndex, int slot, const QVariantMap& ov);
    Q_INVOKABLE int addHostProfile(int computerIndex);                // new slot, or -1
    Q_INVOKABLE void removeHostProfile(int computerIndex, int slot);

    // ── Now streaming (6.0.0) ────────────────────────────────────────────────────────────
    /**
     * What the host card shows INSTEAD of Last played while the host has a session up: the
     * running entry's name and artwork, found through `currentGameId` in the app list — the
     * same source the host page's STREAMING tag reads, so the two screens cannot disagree
     * about what is running.
     *
     * Returns an EMPTY map when the host is not online, has nothing running, or runs an id
     * its app list does not carry. The card then falls back to Last played, whose button
     * already opens the host page while the host is busy — never a Resume that could not
     * find what to resume.
     */
    Q_INVOKABLE QVariantMap runningAppFor(int computerIndex) const;
    /** The size of a Virtual Display on this computer when Settings, its profile or its session menu fix one; empty = this screen's. */
    Q_INVOKABLE QSize fixedDisplaySize(int computerIndex) const;

    /// "2 h ago", "yesterday", "3 days ago" — the wording the host used to send with its own
    /// last-session reply, kept identical now that the client works it out for itself.
    static QString formatAgo(const QDateTime& utcStamp);

signals:
    void pairingCompleted(QVariant error);
    void connectionTestCompleted(int result, QString blockedPorts);
    /**
     * The magic packet is away (or could not be sent at all — no MAC on record, every
     * send refused). Says nothing about the host: it has not had time to hear it yet.
     */
    void wakeCompleted(int computerIndex, bool sent);
    void localLinkReady(const QString& uuid, const QVariantMap& result);

    void idleTimeoutReceived(QString uuid, bool ok, int minutes, bool canChange, QString error);
    void hostUpdateResult(QString uuid, bool ok, QString message);
    void hostStopResult(QString uuid, bool ok, QString message);
    void connectionLogReceived(QString uuid, bool ok, bool enabled, QVariantList entries, QString error);

    void layoutRevisionChanged();

private slots:
    void handleComputerStateChanged(QSharedPointer<NvComputer> computer);

    void handlePairingCompleted(QSharedPointer<NvComputer> computer, QString error);

private:
    void bumpLayoutRevision();


    QVector<QSharedPointer<NvComputer>> m_Computers;
    // Host updates ignored on this device: computer uuid -> version ([hostUpdateIgnored]).
    QHash<QString, QString> m_IgnoredHostUpdates;
    int m_LayoutRevision = 0;
    // The theme the stage pictures were last served for: each theme has its own (13/10/2026),
    // so a theme change repaints every card.
    bool m_StageLight = false;
    ComputerManager* m_ComputerManager;
    QString m_PairingComputerUuid;
};
