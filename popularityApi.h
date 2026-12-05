#pragma once

#include <QObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QJsonObject>
#include <QHash>
#include <QMap>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include "config.h"

enum class PlatformCategory : int
{
    Xbox = 1,
    PlayStation = 2,
    Steam = 3,
    Stadia = 5,
    EpicGamesStore = 6
};

inline QString platformCategoryToString(PlatformCategory cat)
{
    switch (cat)
    {
        case PlatformCategory::Xbox: return "Xbox";
        case PlatformCategory::PlayStation: return "PlayStation";
        case PlatformCategory::Steam: return "Steam";
        case PlatformCategory::Stadia: return "Stadia";
        case PlatformCategory::EpicGamesStore: return "Epic Games Store";
        default: return "Unknown";
    }
}

inline bool isValidPlatformCategory(int categoryId)
{
    return (categoryId >= 1 && categoryId <= 6 && categoryId != 4);
}

struct PopularityLiveStats
{
    int pastHourPlayers = -1; // approx. players past hour (/now/pasthour)
    int peak24h = -1;         // 24-hour hourly peak (/now/hourly)
    int peak7d = -1;          // 7-day hourly peak (/now/hourly)

    bool hasPastHour() const { return pastHourPlayers >= 0; }
    bool hasPeak24h() const { return peak24h >= 0; }
    bool hasPeak7d() const { return peak7d >= 0; }
    bool isValid() const { return hasPastHour() || hasPeak24h() || hasPeak7d(); }
};
Q_DECLARE_METATYPE(PopularityLiveStats)

class PopularityApi : public QObject
{
    Q_OBJECT

public:
    explicit PopularityApi(QObject* parent = nullptr);
    void requestLiveStats(int requestId);
    void requestPlatformDistribution(int requestId);

    // Helpers exposed for unit testing
    static qint64 roundedNowMs(qint64 nowMs = -1);
    static int parsePastHourResponse(const QByteArray& data, QString& error);
    static bool parseHourlyPeaks(const QByteArray& data, qint64 beforeMs, int& peak24h, int& peak7d, QString& error);

signals:
    void liveStatsReady(const PopularityLiveStats& stats, const QString& error, int requestId);
    void platformDistributionReceived(const QMap<PlatformCategory, int>& platformStats, int requestId);

private slots:
    void onPastHourReplyFinished();
    void onHourlyReplyFinished();
    void onPlatformDistributionFinished();

private:
    struct PendingLiveRequest
    {
        qint64 beforeMs = 0;
        int pendingReplies = 0;
        PopularityLiveStats stats;
        QStringList errors;
    };

    void setStandardHeaders(QNetworkRequest& request);
    QNetworkRequest createRequest(const QUrl& url);
    bool validateReply(QNetworkReply* reply, QByteArray& data, QString& error);
    void finalizeLiveRequest(int requestId);

    QNetworkAccessManager m_net;
    QHash<int, PendingLiveRequest> m_pendingLiveRequests;

    static constexpr int REQUEST_TIMEOUT_MS = 8000;
    static constexpr qint64 CACHE_BUCKET_MS = 15LL * 60 * 1000;
};