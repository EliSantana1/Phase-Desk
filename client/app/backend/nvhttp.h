#pragma once

#include "identitymanager.h"
#include "nvapp.h"
#include "nvaddress.h"
#include "streaming/video/pyrowave/pyrowavelinkpolicy.h"

#include <Limelight.h>

#include <atomic>
#include <functional>

#include <QUrl>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QImage>
#include <QVector>

#include <exception>

class NvComputer;

class NvDisplayMode
{
public:
    bool operator==(const NvDisplayMode& other) const
    {
        return width == other.width &&
                height == other.height &&
                refreshRate == other.refreshRate;
    }

    int width;
    int height;
    int refreshRate;
};
Q_DECLARE_TYPEINFO(NvDisplayMode, Q_PRIMITIVE_TYPE);

class GfeHttpResponseException : public std::exception
{
public:
    GfeHttpResponseException(int statusCode, QString message) :
        m_StatusCode(statusCode),
        m_StatusMessage(message.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_StatusMessage.constData();
    }

    const char* getStatusMessage() const
    {
        return m_StatusMessage.constData();
    }

    int getStatusCode() const
    {
        return m_StatusCode;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_StatusMessage) + " (Error " + QString::number(m_StatusCode) + ")";
    }

private:
    int m_StatusCode;
    QByteArray m_StatusMessage;
};

class QtNetworkReplyException : public std::exception
{
public:
    QtNetworkReplyException(QNetworkReply::NetworkError error, QString errorText) :
        m_Error(error),
        m_ErrorText(errorText.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_ErrorText.constData();
    }

    const char* getErrorText() const
    {
        return m_ErrorText.constData();
    }

    QNetworkReply::NetworkError getError() const
    {
        return m_Error;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_ErrorText) + " (Error " + QString::number(m_Error) + ")";
    }

private:
    QNetworkReply::NetworkError m_Error;
    QByteArray m_ErrorText;
};

class NvHTTP : public QObject
{
    Q_OBJECT

public:
    enum NvLogLevel {
        NVLL_NONE,
        NVLL_ERROR,
        NVLL_VERBOSE
    };

    explicit NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert, bool useTrueUid, QNetworkAccessManager* nam = nullptr, bool preferHttps = false);

    explicit NvHTTP(NvComputer* computer, QNetworkAccessManager* nam = nullptr);

    static
    int
    getCurrentGame(QString serverInfo);

    QString
    getServerInfo(NvLogLevel logLevel, bool fastFail = false);

    // PyroWave Test (7.0.0, from Nonary's tree at f96b0524). The host sends UDP at kbps to a
    // socket opened here, over a pinned HTTPS request that only paired clients may make (Vibeshine
    // and Vibepollo 2.0.1). With burstFps set (PyroWaveUdpProbeBurstVersion 1) the same packets
    // leave as video frames at that cadence, paced at paceKbps in the stream's 1 ms groups; only
    // loss is meaningful for those probes. Throws on an unsupported or failed request.
    PyroWaveLink::Result probePyroWaveUdp(int kbps, int packetSize, const std::atomic<bool>& cancelled,
                                          bool useHandshake = true, int burstFps = 0, int paceKbps = 0);

    // The shared clipboard (Apollo / Vibepollo's /actions/clipboard, text only). Get fills text,
    // set sends it. Returns the HTTP status, or 0 when the request did not get an answer. Only a
    // paired client the host has allowed may use it, and only while it has a session there.
    // The text is never logged.
    int clipboardRequest(bool set, QByteArray& text, int maxBytes, int timeoutMs);

    static
    void
    verifyResponseStatus(QString xml);

    static
    QString
    getXmlString(QString xml,
                 QString tagName);

    static
    QByteArray
    getXmlStringFromHex(QString xml,
                        QString tagName);

    QString
    openConnectionToString(QUrl baseUrl,
                           QString command,
                           QString arguments,
                           int timeoutMs,
                           NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    QByteArray
    openConnectionToByteArray(QUrl url,
                              const QByteArray* postBody,
                              QString contentType,
                              int timeoutMs,
                              NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    void setServerCert(QSslCertificate serverCert);
    void setPreferHttps(bool preferHttps);
    void setAddress(NvAddress address);
    void setHttpsPort(uint16_t port);
    void setTrueUid(bool useTrueUid);

    NvAddress address();

    QSslCertificate serverCert();

    uint16_t httpPort();

    uint16_t httpsPort();

    bool useTrueUid();

    static
    QVector<int>
    parseQuad(QString quad);

    void
    quitApp();

    // Phase Desk Host's idle timeout (/phasedesk/idle-timeout): returns its minutes (0: never)
    // and whether this client may change it. setMinutes >= 0 also sets it, which needs the
    // host's "Change host settings" permission. Throws as the other requests do (404: a host
    // without it).
    int
    idleTimeout(int setMinutes, bool* canChange);

    // Phase Desk Host updates itself (/phasedesk/update?install=<version>), which needs the
    // host's "Change host settings" permission. Throws as the other requests do (409: the host
    // says why it can't, in the message; 404: a host without it).
    void
    installHostUpdate(const QString& version);

    // Phase Desk Host: stop the host (any paired device). Throws as the other requests do.
    void
    stopHost();

    // Phase Desk Host's recent connections (/phasedesk/connection-log), newest first: maps
    // with device, app, start and end (Unix seconds; end 0: still connected). Needs the
    // host's "Change host settings" permission; *enabled is false when the host keeps no
    // history. Throws as the other requests do.
    QVariantList
    connectionLog(bool* enabled);

    void
    startApp(QString verb,
             bool isGfe,
             int appId,
             PSTREAM_CONFIGURATION streamConfig,
             bool sops,
             bool localAudio,
             int gamepadMask,
             bool persistGameControllersOnDisconnect,
             bool clientVrrRequested,
             QString& rtspSessionUrl,
             bool& virtualDisplayReady,
             const QString& extraLaunchArgs = QString());

    QVector<NvApp>
    getAppList();

    QImage
    getBoxArt(int appId);

    static
    QVector<NvDisplayMode>
    getDisplayModeList(QString serverInfo);

    QUrl m_BaseUrlHttp;
    QUrl m_BaseUrlHttps;
private:
    void
    handleSslErrors(QNetworkReply* reply, const QList<QSslError>& errors);

    QNetworkReply*
    openConnection(QUrl baseUrl,
                   QString command,
                   QString arguments,
                   int timeoutMs,
                   NvLogLevel logLevel,
                   const std::function<QString(QNetworkReply*)>& receiveHeaders = {});

    QNetworkReply*
    openConnection(QUrl url,
                   const QByteArray* postBody,
                   QString contentType,
                   int timeoutMs,
                   NvLogLevel logLevel,
                   const std::function<QString(QNetworkReply*)>& receiveHeaders = {},
                   bool pyroWaveProbe = false);

    NvAddress m_Address;
    QNetworkAccessManager* m_Nam;
    QSslCertificate m_ServerCert;
    bool m_PreferHttps;
    bool m_UseTrueUid;
};
