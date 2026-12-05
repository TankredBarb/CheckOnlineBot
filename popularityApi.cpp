#include "popularityApi.h"
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>
#include <QDebug>
#include <cmath>
#include <limits>

PopularityApi::PopularityApi(QObject* parent)
    : QObject(parent)
{
}

void PopularityApi::setStandardHeaders(QNetworkRequest& request)
{
    request.setHeader(QNetworkRequest::UserAgentHeader, Config::USER_AGENT);
    request.setRawHeader("x-api-key", Config::POPULARITY_API_KEY.toUtf8());
    request.setRawHeader("accept", "*/*");
    request.setRawHeader("accept-language", "ru;q=0.6");
    request.setRawHeader("cache-control", "no-cache");
    request.setRawHeader("origin", "https://popularity.report");
    request.setRawHeader("pragma", "no-cache");
    request.setRawHeader("referer", "https://popularity.report/");
    request.setRawHeader("sec-ch-ua", Config::SEC_CH_UA.toUtf8());
    request.setRawHeader("sec-ch-ua-mobile", "?0");
    request.setRawHeader("sec-ch-ua-platform", "\"Windows\"");
    request.setRawHeader("sec-fetch-dest", "empty");
    request.setRawHeader("sec-fetch-mode", "cors");
    request.setRawHeader("sec-fetch-site", "same-site");
    request.setRawHeader("sec-gpc", "1");
}

QNetworkRequest PopularityApi::createRequest(const QUrl& url)
{
    QNetworkRequest request(url);
    setStandardHeaders(request);
    request.setTransferTimeout(REQUEST_TIMEOUT_MS);
    return request;
}

bool PopularityApi::validateReply(QNetworkReply* reply, QByteArray& data, QString& error)
{
    if (reply->error() != QNetworkReply::NoError)
    {
        error = QString("Network error: %1").arg(reply->errorString());
        return false;
    }

    int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (httpCode != 200)
    {
        error = QString("Popularity server returned status %1").arg(httpCode);
        return false;
    }

    data = reply->readAll();
    return true;
}

qint64 PopularityApi::roundedNowMs(qint64 nowMs)
{
    const qint64 ts = (nowMs >= 0) ? nowMs : QDateTime::currentMSecsSinceEpoch();
    return (ts / CACHE_BUCKET_MS) * CACHE_BUCKET_MS;
}

int PopularityApi::parsePastHourResponse(const QByteArray& data, QString& error)
{
    // /now/pasthour returns a bare JSON number (e.g. "25874"), which QJsonDocument rejects in Qt 6
    const QByteArray trimmed = data.trimmed();
    bool ok = false;
    const double val = trimmed.toDouble(&ok);
    if (!ok || !std::isfinite(val) || val < 0.0 || val > static_cast<double>(std::numeric_limits<int>::max()))
    {
        error = "Invalid pasthour player count from Popularity.report";
        return -1;
    }

    return static_cast<int>(std::lround(val));
}

bool PopularityApi::parseHourlyPeaks(const QByteArray& data, qint64 beforeMs, int& peak24h, int& peak7d, QString& error)
{
    peak24h = -1;
    peak7d = -1;

    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isNull() || !doc.isArray() || doc.array().isEmpty())
    {
        error = "Invalid hourly JSON format from Popularity.report";
        return false;
    }

    constexpr qint64 MS_PER_HOUR = 60LL * 60 * 1000;
    const qint64 cutoff24hMs = beforeMs - 24LL * MS_PER_HOUR;
    const qint64 cutoff7dMs = beforeMs - 7LL * 24LL * MS_PER_HOUR;

    int max24h = -1;
    int max7d = -1;
    bool found24h = false;
    bool found7d = false;

    const QJsonArray entries = doc.array();
    for (const QJsonValue& val : entries)
    {
        if (!val.isObject())
            continue;

        const QJsonObject obj = val.toObject();
        const QDateTime dt = QDateTime::fromString(obj["date"].toString(), Qt::ISODate);
        if (!dt.isValid())
            continue;

        if (!obj["players"].isDouble())
            continue;

        const double rawPlayers = obj["players"].toDouble();
        if (!std::isfinite(rawPlayers) || rawPlayers < 0.0 || rawPlayers > static_cast<double>(std::numeric_limits<int>::max()))
            continue;

        const int players = static_cast<int>(std::lround(rawPlayers));

        const qint64 tsMs = dt.toMSecsSinceEpoch();
        if (tsMs > cutoff24hMs && (!found24h || players > max24h))
        {
            max24h = players;
            found24h = true;
        }
        if (tsMs > cutoff7dMs && (!found7d || players > max7d))
        {
            max7d = players;
            found7d = true;
        }
    }

    if (found24h)
        peak24h = max24h;
    if (found7d)
        peak7d = max7d;

    if (!found24h && !found7d)
    {
        error = "Popularity hourly API returned no recent data";
        return false;
    }

    return true;
}

void PopularityApi::requestLiveStats(int requestId)
{
    const qint64 beforeMs = roundedNowMs();

    PendingLiveRequest state;
    state.beforeMs = beforeMs;
    state.pendingReplies = 2;
    m_pendingLiveRequests.insert(requestId, state);

    const QUrl pastHourUrl(QString("%1/now/pasthour?after=0&before=%2")
                               .arg(Config::POPULARITY_API_BASE_URL)
                               .arg(beforeMs));
    QNetworkReply* pastHourReply = m_net.get(createRequest(pastHourUrl));
    pastHourReply->setProperty("requestId", requestId);
    connect(pastHourReply, &QNetworkReply::finished, this, &PopularityApi::onPastHourReplyFinished);

    const QUrl hourlyUrl(QString("%1/now/hourly?after=0&before=%2")
                             .arg(Config::POPULARITY_API_BASE_URL)
                             .arg(beforeMs));
    QNetworkReply* hourlyReply = m_net.get(createRequest(hourlyUrl));
    hourlyReply->setProperty("requestId", requestId);
    connect(hourlyReply, &QNetworkReply::finished, this, &PopularityApi::onHourlyReplyFinished);
}

void PopularityApi::onPastHourReplyFinished()
{
    auto* reply = qobject_cast<QNetworkReply*>(sender());
    if (!reply)
        return;

    const int requestId = reply->property("requestId").toInt();
    if (!m_pendingLiveRequests.contains(requestId))
    {
        reply->deleteLater();
        return;
    }

    PendingLiveRequest& state = m_pendingLiveRequests[requestId];
    QByteArray data;
    QString err;
    if (validateReply(reply, data, err))
    {
        const int pastHour = parsePastHourResponse(data, err);
        if (pastHour >= 0)
            state.stats.pastHourPlayers = pastHour;
        else if (!err.isEmpty())
            state.errors.append(QString("pasthour: %1").arg(err));
    }
    else
    {
        state.errors.append(QString("pasthour: %1").arg(err));
    }

    reply->deleteLater();
    state.pendingReplies--;
    if (state.pendingReplies <= 0)
        finalizeLiveRequest(requestId);
}

void PopularityApi::onHourlyReplyFinished()
{
    auto* reply = qobject_cast<QNetworkReply*>(sender());
    if (!reply)
        return;

    const int requestId = reply->property("requestId").toInt();
    if (!m_pendingLiveRequests.contains(requestId))
    {
        reply->deleteLater();
        return;
    }

    PendingLiveRequest& state = m_pendingLiveRequests[requestId];
    QByteArray data;
    QString err;
    if (validateReply(reply, data, err))
    {
        int peak24h = -1;
        int peak7d = -1;
        if (parseHourlyPeaks(data, state.beforeMs, peak24h, peak7d, err))
        {
            state.stats.peak24h = peak24h;
            state.stats.peak7d = peak7d;
        }
        else if (!err.isEmpty())
        {
            state.errors.append(QString("hourly: %1").arg(err));
        }
    }
    else
    {
        state.errors.append(QString("hourly: %1").arg(err));
    }

    reply->deleteLater();
    state.pendingReplies--;
    if (state.pendingReplies <= 0)
        finalizeLiveRequest(requestId);
}

void PopularityApi::finalizeLiveRequest(int requestId)
{
    const PendingLiveRequest state = m_pendingLiveRequests.take(requestId);
    const QString combinedError = state.errors.join("; ");
    if (!combinedError.isEmpty())
    {
        qWarning() << "[PopularityApi] Live stats errors for request" << requestId << ":" << combinedError;
    }
    emit liveStatsReady(state.stats, combinedError, requestId);
}

void PopularityApi::requestPlatformDistribution(int requestId)
{
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    QUrl url(QString("%1/platforms?before=%2").arg(Config::POPULARITY_API_BASE_URL).arg(now));

    QNetworkRequest request = createRequest(url);

    QNetworkReply* reply = m_net.get(request);
    reply->setProperty("requestId", requestId);
    connect(reply, &QNetworkReply::finished, this, &PopularityApi::onPlatformDistributionFinished);
}

void PopularityApi::onPlatformDistributionFinished()
{
    auto* reply = qobject_cast<QNetworkReply*>(sender());
    if (!reply)
        return;

    int requestId = reply->property("requestId").toInt();

    if (reply->error() != QNetworkReply::NoError)
    {
        qWarning() << "[PopularityApi] Platform distribution network error:" << reply->errorString();
        reply->deleteLater();
        return;
    }

    int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (httpCode != 200)
    {
        qWarning() << "[PopularityApi] Platform distribution HTTP error:" << httpCode;
        reply->deleteLater();
        return;
    }

    QByteArray data = reply->readAll();
    QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isNull() || !doc.isArray())
    {
        qWarning() << "[PopularityApi] Platform distribution: Invalid or non-array JSON";
        reply->deleteLater();
        return;
    }

    QJsonArray array = doc.array();

    QMap<PlatformCategory, int> platformStats;
    platformStats[PlatformCategory::Xbox] = 0;
    platformStats[PlatformCategory::PlayStation] = 0;
    platformStats[PlatformCategory::Steam] = 0;
    platformStats[PlatformCategory::Stadia] = 0;
    platformStats[PlatformCategory::EpicGamesStore] = 0;

    for (const QJsonValue& val : array)
    {
        QJsonObject obj = val.toObject();
        int categoryId = obj["category"].toInt();
        int players = obj["players"].toInt();

        if (!isValidPlatformCategory(categoryId))
            continue;

        PlatformCategory cat = static_cast<PlatformCategory>(categoryId);
        platformStats[cat] += players;
    }

    emit platformDistributionReceived(platformStats, requestId);

    reply->deleteLater();
}