/*
 * SiteWatch
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "ui/MainWindow.h"
#include "publish/SiteAnalysis.h"

#include <morfbeacon/PresenceService.h>
#include <morfbeacon/IMetricsProvider.h>
#include <morfupdate/UpdateDialog.h>

#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QHeaderView>
#include <QLabel>
#include <QFrame>
#include <QStyle>
#include <QCheckBox>
#include <QDateEdit>
#include <QMessageBox>
#include <QApplication>
#include <QFileInfo>
#include <QPainter>
#include <QPen>
#include <QMargins>
#include <QLocale>
#include <QEventLoop>
#include <QTimer>
#include <QThreadPool>
#include <QRunnable>
#include <atomic>
#include <cstdlib>
#include <future>
#include <memory>
#include "github/GitHubSync.h"
#include <QUrl>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QNetworkReply>
#include <QStatusBar>
#include <QProgressBar>
#include <QPixmap>
#include <QPolygonF>
#include <QEvent>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QActionGroup>
#include <QKeySequence>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QDateTime>
#include <QtCharts/QChart>
#include <QtCharts/QChartView>
#include <QtCharts/QLineSeries>
#include <QtCharts/QPieSeries>
#include <QtCharts/QPieSlice>
#include <QtCharts/QValueAxis>

#include <QMap>
#include <algorithm>
#include <vector>
#include <set>
#include <cctype>
#include <filesystem>

#include "core/cache/CacheManager.h"
#include "core/io/GzReader.h"
#include "core/parser/ApacheLogParser.h"
#include "core/analytics/StatsEngine.h"
#include "core/analytics/BotDetector.h"
#include "core/net/SftpClient.h"
#include "ui/NetPump.h"
#include "collector/CollectorSync.h"
#include "collector/CollectorClient.h"
#include <QToolButton>
#include <QMenu>
#include <QFileDialog>
#include <QDesktopServices>
#include <QUdpSocket>
#include <QHostAddress>
#include <QVector>
#include <QPair>
#include "core/net/LogDiscovery.h"
#include "ui/SettingsDialog.h"
#include "ui/GitHubPage.h"
#include <QStackedWidget>
#include "ui/DetailDialog.h"
#include "ui/CacheCleanupDialog.h"
#include "ui/CoherenceDialog.h"
#include "ui/UrlReport.h"
#include "ui/Theme.h"
#include "ui/Icons.h"
#include <QClipboard>
#include <QStringList>

#ifndef SITEWATCH_VERSION
#define SITEWATCH_VERSION "dev"
#endif

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Constantes et helpers locaux
// ---------------------------------------------------------------------------
namespace {

struct RobotCategory {
    QString name;
    QString color;               // couleur du donut / de la legende
    std::vector<QString> engines;
};

const std::vector<RobotCategory> kRobotCategories = {
    {"IA",                   "#7c3aed", {"Claude", "OpenAI", "Perplexity"}},
    {"Moteurs de recherche", "#2563eb", {"Google", "Bing", "Apple"}},
    {"SEO",                  "#16a34a", {"Semrush", "Ahrefs", "MJ12", "DotBot"}},
    {"Divers",               "#9ca3af", {"Facebook", "Autres"}},
};

class SortItem : public QTableWidgetItem {
public:
    explicit SortItem(const QString& text) : QTableWidgetItem(text) {}

    bool operator<(const QTableWidgetItem& other) const override {
        const QVariant left = data(Qt::UserRole);
        const QVariant right = other.data(Qt::UserRole);
        if (left.isValid() && right.isValid()) {
            bool okL = false, okR = false;
            const double l = left.toDouble(&okL);
            const double r = right.toDouble(&okR);
            if (okL && okR) return l < r;
            return left.toString() < right.toString();
        }
        return text() < other.text();
    }
};

// Formatage des entiers avec separateur de milliers a la francaise (96 840).
QString num(long n) {
    return QLocale(QLocale::French, QLocale::France).toString(static_cast<qlonglong>(n));
}

QString pct(long value, long total) {
    if (total <= 0) return "0,0 %";
    double p = 100.0 * static_cast<double>(value) / static_cast<double>(total);
    return QString::number(p, 'f', 1).replace('.', ',') + " %";
}

QString humanSize(unsigned long long bytes) {
    double mo = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mo >= 1.0) return QString::number(mo, 'f', 1).replace('.', ',') + " Mo";
    double ko = static_cast<double>(bytes) / 1024.0;
    return QString::number(ko, 'f', 1).replace('.', ',') + " Ko";
}

long sumAttacks(const Stats& s) {
    long total = 0;
    for (const auto& [label, count] : s.attackActivity) total += count;
    return total;
}

long botOf(const Stats& s, const char* engine) {
    auto it = s.botCounts.find(engine);
    return it != s.botCounts.end() ? it->second : 0L;
}

long aiBots(const Stats& s) {
    return botOf(s, "Claude") + botOf(s, "OpenAI") + botOf(s, "Perplexity");
}

long normalActivityTotal(const Stats& s) {
    long total = 0;
    for (const auto& [label, count] : s.normalActivity) total += count;
    return total;
}

double ratioOf(long value, long total) {
    return total > 0 ? 100.0 * static_cast<double>(value) / static_cast<double>(total) : 0.0;
}

int healthLevel(const Stats& s) {
    const long total = s.totalRequests;
    const double attackRatio = ratioOf(sumAttacks(s), total);
    const double error404Ratio = ratioOf(s.errors404, total);

    int level = 0;
    level = std::max(level, s.errors500 == 0 ? 0 : (s.errors500 <= 10 ? 1 : 2));
    level = std::max(level, attackRatio < 1.0 ? 0 : (attackRatio < 5.0 ? 1 : 2));
    level = std::max(level, error404Ratio < 2.0 ? 0 : (error404Ratio < 10.0 ? 1 : 2));
    return level;
}

// Couleur (thème) d'un niveau de gravité : 0 = ok, 1 = avertissement, 2 = danger.
QString stateHex(int level) {
    return Theme::instance().color(level >= 2 ? "danger" : level == 1 ? "warn" : "ok");
}
QColor stateColor(int level) { return QColor(stateHex(level)); }

QString healthLabel(int level) {
    if (level >= 2) return "Intervention recommandée";
    if (level == 1) return "À surveiller";
    return "Normal";
}

QString attentionSummary(const Stats& s) {
    QStringList points;
    const long attacks = sumAttacks(s);
    auto attack = [&](const char* label) {
        auto it = s.attackActivity.find(label);
        return it != s.attackActivity.end() ? it->second : 0L;
    };
    const long xmlRpcCount = attack("XML-RPC");
    const long ai = aiBots(s);
    const long google = botOf(s, "Google");
    const long wp = normalActivityTotal(s);

    if (s.errors500 > 0) points << QString("%1 erreur(s) 500").arg(num(s.errors500));
    if (xmlRpcCount > 0) points << QString("Activité XML-RPC (%1)").arg(num(xmlRpcCount));
    else if (attacks > 0) points << QString("%1 tentative(s) d'attaque").arg(num(attacks));
    if (s.errors404 > 0) points << QString("%1 erreur(s) 404").arg(num(s.errors404));
    if (wp > 0 && ratioOf(wp, s.totalRequests) >= 25.0)
        points << "Activité WordPress élevée";
    if (ai > 0) points << QString("%1 robot(s) IA").arg(num(ai));
    if (s.totalRequests > 0 && google == 0) points << "Google peu actif";

    return points.isEmpty() ? "Rien à signaler" : points.mid(0, 3).join(" · ");
}

QString recommendedAction(const Stats& s) {
    const long attacks = sumAttacks(s);
    const long ai = aiBots(s);
    const long google = botOf(s, "Google");
    const long wp = normalActivityTotal(s);

    if (s.errors500 > 0) return "Analyser les erreurs serveur";
    if (attacks > 0) return "Examiner les attaques";
    if (s.errors404 > 0) return "Vérifier les erreurs 404";
    if (wp > 0 && ratioOf(wp, s.totalRequests) >= 25.0) return "Contrôler les plugins WordPress";
    if (s.totalRequests > 0 && google == 0) return "Vérifier le référencement";
    if (ai > 0) return "Surveiller les robots IA";
    return "Rien à signaler";
}

QTableWidgetItem* textItem(const QString& text, const QVariant& sortValue = {}) {
    auto* item = new SortItem(text);
    if (sortValue.isValid()) item->setData(Qt::UserRole, sortValue);
    return item;
}

QTableWidgetItem* numberItem(long value) {
    auto* item = new SortItem(num(value));
    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    item->setData(Qt::UserRole, static_cast<qlonglong>(value));
    return item;
}

QTableWidget* makeTable(const QString& col1, const QString& col2) {
    auto* t = new QTableWidget;
    t->setColumnCount(2);
    t->setHorizontalHeaderLabels({col1, col2});
    t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    t->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->verticalHeader()->setVisible(false);
    t->setShowGrid(false);
    return t;
}

void setRows(QTableWidget* t, const std::vector<std::pair<QString, long>>& rows) {
    t->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        t->setItem(i, 0, new QTableWidgetItem(rows[i].first));
        auto* v = new QTableWidgetItem(num(rows[i].second));
        v->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        t->setItem(i, 1, v);
    }
}

// Variante a 3 colonnes : libelle / valeur / pourcentage du total.
void setRows3(QTableWidget* t, const std::vector<std::pair<QString, long>>& rows,
              long total) {
    t->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        t->setItem(i, 0, new QTableWidgetItem(rows[i].first));
        auto* v = new QTableWidgetItem(num(rows[i].second));
        v->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        t->setItem(i, 1, v);
        auto* p = new QTableWidgetItem(pct(rows[i].second, total));
        p->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        p->setForeground(QColor(Theme::instance().color("textMuted")));
        t->setItem(i, 2, p);
    }
}

QTableWidget* makeTable3(const QString& c1, const QString& c2, const QString& c3) {
    auto* t = new QTableWidget;
    t->setColumnCount(3);
    t->setHorizontalHeaderLabels({c1, c2, c3});
    t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    t->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    t->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->verticalHeader()->setVisible(false);
    t->setShowGrid(false);
    return t;
}

// Gravite d'une categorie de l'onglet Securite (true = rouge, false = orange).
bool isSevereLabel(const QString& label) {
    static const QStringList rouge = {
        "XML-RPC", "shells / eval", "phpMyAdmin", "install.php",
        "CGI-BIN", "backup / dump", "Erreurs 500"};
    return rouge.contains(label);
}

std::vector<std::pair<QString, long>> sortedByValue(
        const std::map<std::string, long>& data, int maxRows = 0) {
    std::vector<std::pair<QString, long>> rows;
    rows.reserve(data.size());
    for (const auto& [k, v] : data)
        rows.emplace_back(QString::fromStdString(k), v);
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    if (maxRows > 0 && static_cast<int>(rows.size()) > maxRows)
        rows.resize(maxRows);
    return rows;
}

// Un fichier de log o2switch du domaine principal est nommé
// "<domaine sans les points>.bifr7024.odns.fr-<Mois>-<Année>.gz"
// (ex. morfredus.fr -> "morfredusfr.bifr7024.odns.fr-Jul-2026.gz").
// On compare donc le PRÉFIXE du nom (avant le 1er point) au domaine de la
// config privé de ses points. Cela exclut les sous-domaines (dev., test.,
// sarah., stats.…) et fonctionne pour tout TLD (.fr, .com, etc.).
std::string lowerStr(const std::string& s) {
    std::string r; r.reserve(s.size());
    for (unsigned char c : s) r += static_cast<char>(std::tolower(c));
    return r;
}

bool matchesAny(const std::string& lurl, std::initializer_list<const char*> pats) {
    for (const char* p : pats)
        if (lurl.find(p) != std::string::npos) return true;
    return false;
}

// Fonctionnement interne de WordPress (dual-usage), pas une vraie attaque.
bool isWordPressInternal(const std::string& url) {
    return matchesAny(lowerStr(url), {
        "xmlrpc.php", "wp-cron.php", "admin-ajax.php", "wp-login",
        "/wp-json", "/wp-admin", "/wp-includes/", "wp-content", "wp-embed", "wp-trackback"});
}

// Scan/attaque externe probable (aucune raison légitime sur un site WordPress).
bool isProbableAttack(const std::string& url) {
    return matchesAny(lowerStr(url), {
        "phpmyadmin", "/pma", "/mysql", "install.php", "cgi-bin", "shell",
        "eval(", ".php7", "wp-config", "/.env", "author=", "/backup", ".sql",
        ".bak", "/old/", "/wordpress/", "/.git", "/vendor/", "/.aws", "/config"});
}

// Requête technique/système (robots, sitemap, favicon, .well-known…).
bool isSystemRequest(const std::string& url) {
    return matchesAny(lowerStr(url), {
        "robots.txt", "sitemap", "favicon", ".well-known", "ads.txt",
        "humans.txt", "security.txt", "apple-touch-icon", "browserconfig.xml", "/feed"});
}

// Appartenance d'un fichier à un site : logique déplacée dans le module cœur
// LogDiscovery (portable, testable). Conservée ici comme mince adaptateur pour
// ne pas alourdir les nombreux points d'appel de l'interface.
bool fileBelongsToSite(const std::string& filename, const std::string& name,
                       const std::string& logMatch = "") {
    return logdiscovery::belongsToSite(filename, name, logMatch);
}

// Calcule les statistiques d'un site sur une période (sans conserver les entrées).
Stats analyzeSiteStats(const std::string& cacheRoot, const SiteConfig& site,
                       const std::string& fromStr, const std::string& toStr) {
    CacheManager cache(cacheRoot);
    StatsEngine engine;
    for (const std::string& file : cache.localLogs(site.name)) {
        if (!fileBelongsToSite(fs::path(file).filename().string(), site.name, site.logMatch)) continue;
        GzReader::readLines(file, [&](const std::string& line) {
            LogEntry e = ApacheLogParser::parseLine(line);
            if (e.valid && e.date >= fromStr && e.date <= toStr) engine.ingest(e);
        });
    }
    return engine.result();
}

// Remplace le dernier widget d'un layout par un nouveau.
void replaceLast(QLayout* layout, QWidget* fresh) {
    if (QLayoutItem* item = layout->takeAt(layout->count() - 1)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    if (auto* box = qobject_cast<QBoxLayout*>(layout)) {
        box->addWidget(fresh, 1);
    } else {
        layout->addWidget(fresh);
    }
}

} // namespace

// ---------------------------------------------------------------------------
MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("SiteWatch %1 - surveillance des sites et présences en ligne")
                       .arg(QString::fromLatin1(SITEWATCH_VERSION)));
    resize(1180, 720);
    buildUi();
    loadConfiguration();
    if (githubPage_) {
        githubPage_->setConfig(config_);
        githubPage_->refresh();
    }

    // --- Supervision LAN : présence UDP + endpoint /status (morfBeacon) -----
    // Heartbeat « je suis actif » broadcast, plus /status interrogé à la demande
    // par le RaspberryDashboard. Les métriques reflètent la config et la
    // dernière analyse ; elles sont lues au moment de la requête (thread Qt).
    morfbeacon::PresenceConfig beaconCfg;
    beaconCfg.appName    = "SiteWatch";
    beaconCfg.version    = SITEWATCH_VERSION;
    beaconCfg.statusPort = 8881;                // /status dans l'appRange (cf. morfTools/ecosystem.json ; ComponentHub = 8880)

    presenceMetrics_ = std::make_unique<morfbeacon::FunctionMetricsProvider>(
        [this]() {
            QJsonObject m;
            m["sites_configured"]    = static_cast<int>(config_.sites.size());
            m["last_total_requests"] = static_cast<int>(lastStats_.totalRequests);
            m["last_humans"]         = static_cast<int>(lastStats_.humans);
            m["last_bots"]           = static_cast<int>(lastStats_.bots);
            m["last_404"]            = static_cast<int>(lastStats_.errors404);
            if (!lastStats_.lastDate.empty())
                m["last_analysis_date"] = QString::fromStdString(lastStats_.lastDate);
            return m;
        },
        morfbeacon::FunctionMetricsProvider::StateFn{},
        // Activite en cours (contrat `activity/1`) : tout travail d'arriere-plan
        // passe par beginBusy/endBusy (synchro morfCollector, SFTP, consolidation),
        // on declare donc simplement ce libelle. Lu sur le fil de l'interface.
        [this]() {
            QJsonObject a;
            if (busyCount_ <= 0)
                return a;
            const QString t = busyText_.toLower();
            a["type"]       = t.contains(QStringLiteral("synchro")) ? QStringLiteral("synchronisation")
                            : t.contains(QStringLiteral("analyse")) ? QStringLiteral("analyse")
                                                                    : QStringLiteral("traitement");
            a["state"]      = QStringLiteral("running");
            a["started_at"] = static_cast<double>(busySince_);
            a["detail"]     = busyText_;
            return a;
        });

    presence_ = new morfbeacon::PresenceService(beaconCfg, presenceMetrics_.get());
    presence_->start();

    // Écoute PERMANENTE des annonces morfBeacon (comme un superviseur). Le
    // heartbeat n'est émis que toutes les ~15 s : une découverte ponctuelle de
    // quelques secondes le raterait presque toujours. Un écouteur de fond capte
    // la prochaine annonce sans bloquer l'interface. Le heartbeat émet depuis un
    // port éphémère : écouter le 45454 ne crée aucun conflit avec notre propre
    // annonce de présence.
    auto* beaconListener = new QUdpSocket(this);
    if (beaconListener->bind(QHostAddress(QHostAddress::AnyIPv4), 45454,
                             QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        connect(beaconListener, &QUdpSocket::readyRead, this, [this, beaconListener]{
            while (beaconListener->hasPendingDatagrams()) {
                QByteArray buf(int(beaconListener->pendingDatagramSize()), '\0');
                QHostAddress sender;
                beaconListener->readDatagram(buf.data(), buf.size(), &sender);
                const QJsonObject o = QJsonDocument::fromJson(buf).object();
                if (!o.value("proto").toString().startsWith("morfbeacon/"))
                    continue;
                QStringList caps;
                for (const QJsonValue& v : o.value("capabilities").toArray())
                    caps << v.toString();
                QString host = sender.toString();
                if (host.startsWith(QStringLiteral("::ffff:"))) host = host.mid(7);
                const QString app = o.value("app").toString();
                const QString hn   = o.value("host").toString();
                const QString label = hn.isEmpty() ? app : app + " (" + hn + ")";
                const bool isAnalytics = caps.contains(QStringLiteral("advanced_analysis"))
                    && app != QLatin1String("morfBeacon");
                if (isAnalytics) {
                    QString url = QString("http://%1:%2").arg(host).arg(o.value("status_port").toInt());
                    while (url.endsWith(QLatin1Char('/')))
                        url.chop(1);
                    const bool analyticsJustFound = !analyticsSeen_.contains(url);
                    analyticsSeen_.insert(url, label.isEmpty() ? QStringLiteral("morfAnalytics") : label);
                    if (analyticsUrl_.isEmpty())
                        analyticsUrl_ = url;
                    if (!ensureAnalytics().isEmpty() && analyticsButton_) {
                        analyticsButton_->setEnabled(true);
                        analyticsButton_->setToolTip("Ouvrir les analyses avancées dans morfAnalytics");
                    }
                    if (analyticsJustFound) {
                        analyticsCheckedAt_ = 0;   // un morfAnalytics vivant est connu : on recontrole l'epingle
                        flushPendingReports();     // et on renvoie les syntheses restees en attente
                        applyGithubServices();
                        if (lastStats_.totalRequests > 0)
                            publishAnalytics();
                        if (githubPage_)
                            githubPage_->publishToAnalytics();
                    }
                }
                if (!caps.contains(QStringLiteral("collection"))) continue;
                const QString curl = QString("http://%1:%2")
                    .arg(host).arg(o.value("status_port").toInt());
                const bool collectorJustFound = !collectorSeen_.contains(curl);
                collectorSeen_.insert(curl, label.isEmpty() ? QStringLiteral("morfCollector") : label);
                if (collectorUrl_.isEmpty())
                    collectorUrl_ = curl;
                if (collectorJustFound) {
                    applyGithubServices();
                    // Le beacon peut arriver après la synchro d'ouverture (émission
                    // toutes les 15 s) : on rejoue alors le rattrapage, une seule fois.
                    if (!collectorStartupDone_)
                        QTimer::singleShot(500, this, [this]{ startupCollectorSync(); });
                }
            }
        });
    }

    // Vérification silencieuse des mises à jour, peu après l'affichage de l'UI.
    QTimer::singleShot(2000, this, [this]{ checkForUpdates(false); });

    // Synchronisation d'ouverture avec morfCollector (si présent) : pousse la
    // config, alerte sur les sites ajoutés / retirés. Différée pour ne pas
    // retarder l'affichage.
    QTimer::singleShot(300, this, [this]{ startupCollectorSync(); });

    // Remplissage de la verite web : apres le rattrapage collecteur (qui analyse deja
    // les sites qu'il a mis a jour), on consolide ceux dont le cache a change depuis la
    // derniere fois (ex. logs telecharges en SFTP lors d'une session precedente).
    // Marche sans collecteur ni analytics : SiteWatch reste autonome.
    QTimer::singleShot(4000, this, [this]{ consolidateStaleSites(); });
}

MainWindow::~MainWindow() {
    // Les fils de travail s'interrompent entre deux etapes (drapeau) ; on les attend pour qu'aucun
    // ne touche a la fenetre detruite, ni ne retienne le processus apres la fermeture.
    cancel_ = true;
    // Un fil bloque dans une connexion reseau (serveur muet) ne peut pas etre interrompu : apres 8 s on
    // termine le processus plutot que de le laisser vivre sans fenetre (et de laisser le fil toucher
    // une fenetre detruite). Les fichiers sont ecrits de facon atomique (temporaire puis renommage).
    if (!QThreadPool::globalInstance()->waitForDone(8000))
        std::_Exit(0);
    // Arrête heartbeat + serveur AVANT la destruction de presenceMetrics_.
    delete presence_;
}

void MainWindow::checkForUpdates(bool manual) {
    morfupdate::morfUpdateConfig cfg;
    cfg.owner          = "morfredus";
    cfg.repo           = "SiteWatch";
    cfg.currentVersion = SITEWATCH_VERSION;
    // manual : affiche aussi « à jour » et les erreurs ; démarrage : silencieux.
    morfupdate::checkAndNotify(this, "SiteWatch", cfg, /*silentIfUpToDate=*/!manual);
}

QWidget* MainWindow::makeKpiCard(icons::Glyph glyph, const QString& title,
                                 const QString& subRole, Kpi& out) {
    auto* card = new QFrame;
    card->setObjectName("card");
    card->setMinimumHeight(74);
    auto* h = new QHBoxLayout(card);
    h->setContentsMargins(14, 10, 14, 10);
    h->setSpacing(12);

    // Icône de la carte : police d'icônes embarquée, teintée par le thème selon
    // la nature de l'indicateur (propriété « kpi », cf. app.qss).
    auto* icon = new QLabel(icons::ch(glyph));
    icon->setObjectName("cardIcon");
    icon->setProperty("kpi", subRole);
    h->addWidget(icon);

    auto* col = new QVBoxLayout;
    col->setSpacing(2);
    auto* titleLbl = new QLabel(title);
    titleLbl->setObjectName("cardTitle");
    col->addWidget(titleLbl);

    auto* line = new QHBoxLayout;
    line->setSpacing(8);
    out.value = new QLabel("-");
    out.value->setObjectName("cardValue");
    out.sub = new QLabel;
    out.sub->setProperty("kpi", subRole);   // teinté par le thème (voir app.qss)
    line->addWidget(out.value);
    line->addWidget(out.sub);
    line->addStretch();
    col->addLayout(line);
    h->addLayout(col);
    h->addStretch();
    return card;
}

void MainWindow::buildUi() {
    // --- Barre de menus ---
    // Fichier : configuration de l'application et sortie.
    QMenu* fichier = menuBar()->addMenu("Fichier");
    QAction* actConfig = fichier->addAction("Configuration…");
    actConfig->setShortcut(QKeySequence("Ctrl+,"));
    connect(actConfig, &QAction::triggered, this, &MainWindow::onOpenSettings);
    fichier->addSeparator();
    QAction* actClean = fichier->addAction("Effacer les logs téléchargés…");
    connect(actClean, &QAction::triggered, this, &MainWindow::onCleanCache);
    QAction* actCoherence = fichier->addAction("Contrôle de cohérence…");
    connect(actCoherence, &QAction::triggered, this, &MainWindow::onCoherenceCheck);
    fichier->addSeparator();
    QAction* actQuit = fichier->addAction("Quitter");
    actQuit->setShortcut(QKeySequence::Quit);
    connect(actQuit, &QAction::triggered, this, &QWidget::close);

    // Bouton Quitter a droite de la barre de menus : icone seule (porte et fleche), comme
    // dans Ant Renamer Qt. Redessinee au changement de theme pour suivre ses couleurs.
    auto* quitBtn = new QToolButton;
    quitBtn->setAutoRaise(true);
    quitBtn->setToolTip("Quitter");
    quitBtn->setAccessibleName("Quitter");
    quitBtn->setIconSize(QSize(20, 20));
    const auto paintQuit = [quitBtn] {
        QPixmap px(48, 48);
        px.fill(Qt::transparent);
        QPainter p(&px);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(2, 2);   // dessin sur une grille 24 x 24
        p.setPen(QPen(QColor(Theme::instance().color("text")), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF({{10, 4}, {5, 4}, {5, 20}, {10, 20}}));
        p.setPen(QPen(QColor(Theme::instance().color("danger")), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(10, 12), QPointF(20, 12));
        p.drawPolyline(QPolygonF({{16, 8}, {20, 12}, {16, 16}}));
        p.end();
        quitBtn->setIcon(QIcon(px));
    };
    paintQuit();
    connect(&Theme::instance(), &Theme::changed, quitBtn, paintQuit);
    connect(quitBtn, &QToolButton::clicked, this, &QWidget::close);
    // Marge a droite : colle au bord de la fenetre, le bouton est peu lisible.
    auto* quitBox = new QWidget;
    auto* quitLayout = new QHBoxLayout(quitBox);
    quitLayout->setContentsMargins(0, 0, 10, 0);
    quitLayout->addWidget(quitBtn);
    menuBar()->setCornerWidget(quitBox, Qt::TopRightCorner);

    // Analyse : le flux de travail sur le site courant, puis la synchro globale.
    QMenu* analyse = menuBar()->addMenu("Analyse");
    QAction* actDownload = analyse->addAction("Télécharger les logs du site");
    actDownload->setShortcut(QKeySequence("Ctrl+D"));
    connect(actDownload, &QAction::triggered, this, &MainWindow::onSync);
    QAction* actAnalyze = analyse->addAction("Analyser le site");
    actAnalyze->setShortcut(QKeySequence(Qt::Key_F5));
    connect(actAnalyze, &QAction::triggered, this, &MainWindow::onAnalyze);
    QAction* actFind = analyse->addAction("Rechercher…");
    actFind->setShortcut(QKeySequence::Find);   // Ctrl+F
    connect(actFind, &QAction::triggered, this, [this] {
        goToTab("Recherche");
        if (searchEdit_) { searchEdit_->setFocus(); searchEdit_->selectAll(); }
    });
    analyse->addSeparator();
    QMenu* syncAllSub = analyse->addMenu("Tout synchroniser");
    QAction* actSyncAllCol = syncAllSub->addAction("Via morfCollector");
    connect(actSyncAllCol, &QAction::triggered, this, &MainWindow::syncAllViaCollector);
    QAction* actSyncAllLoc = syncAllSub->addAction("En direct (SFTP)");
    connect(actSyncAllLoc, &QAction::triggered, this, &MainWindow::syncAllLocal);

    // --- Affichage : thème + navigation vers les onglets (« Aller à », rempli
    //     en fin de buildUi une fois les onglets créés). ---
    QMenu* affichage = menuBar()->addMenu("Affichage");
    QMenu* themeMenu = affichage->addMenu("Thème");
    auto* themeGroup = new QActionGroup(this);
    themeGroup->setExclusive(true);
    struct { const char* label; Theme::Mode mode; } themes[] = {
        {"Système", Theme::Mode::System},
        {"Clair",   Theme::Mode::Light},
        {"Sombre",  Theme::Mode::Dark},
    };
    const Theme::Mode current = Theme::instance().mode();
    for (const auto& t : themes) {
        QAction* act = themeMenu->addAction(t.label);
        act->setCheckable(true);
        act->setChecked(t.mode == current);
        themeGroup->addAction(act);
        const Theme::Mode m = t.mode;
        connect(act, &QAction::triggered, this, [m] { Theme::instance().apply(m); });
    }

    QMenu* aide = menuBar()->addMenu("Aide");
    QAction* actDoc = aide->addAction("Documentation");
    actDoc->setShortcut(QKeySequence::HelpContents);   // F1
    connect(actDoc, &QAction::triggered, this, &MainWindow::onHelp);
    QAction* actUpdates = aide->addAction("Rechercher les mises à jour…");
    connect(actUpdates, &QAction::triggered, this, [this]{ checkForUpdates(true); });
    aide->addSeparator();
    QAction* actAbout = aide->addAction("À propos de SiteWatch");
    connect(actAbout, &QAction::triggered, this, &MainWindow::onAbout);

    auto* central = new QWidget;
    central->setObjectName("central");
    auto* mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(14, 12, 14, 8);
    mainLayout->setSpacing(12);

    auto* domainBar = new QHBoxLayout;
    sitesDomainBtn_ = new QPushButton(QStringLiteral("Sites"));
    githubDomainBtn_ = new QPushButton(QStringLiteral("GitHub"));
    sitesDomainBtn_->setCheckable(true);
    githubDomainBtn_->setCheckable(true);
    sitesDomainBtn_->setChecked(true);
    domainBar->addWidget(sitesDomainBtn_);
    domainBar->addWidget(githubDomainBtn_);
    domainBar->addStretch();
    mainLayout->addLayout(domainBar);

    domainStack_ = new QStackedWidget;
    auto* webPage = new QWidget;
    auto* webLayout = new QVBoxLayout(webPage);
    webLayout->setContentsMargins(0, 0, 0, 0);
    webLayout->setSpacing(12);
    githubPage_ = new GitHubPage;
    domainStack_->addWidget(webPage);
    domainStack_->addWidget(githubPage_);
    mainLayout->addWidget(domainStack_, 1);
    connect(sitesDomainBtn_, &QPushButton::clicked, this, [this] {
        sitesDomainBtn_->setChecked(true);
        githubDomainBtn_->setChecked(false);
        domainStack_->setCurrentIndex(0);
    });
    connect(githubDomainBtn_, &QPushButton::clicked, this, [this] {
        githubDomainBtn_->setChecked(true);
        sitesDomainBtn_->setChecked(false);
        domainStack_->setCurrentIndex(1);
        githubPage_->setConfig(config_);
        applyGithubServices();
        githubPage_->refresh();
    });
    connect(githubPage_, &GitHubPage::openAnalyticsRequested, this, [this] {
        const QString url = ensureAnalytics();
        if (!url.isEmpty())
            QDesktopServices::openUrl(QUrl(url + "/github"));
    });
    connect(githubPage_, &GitHubPage::collectorChosen, this, &MainWindow::pinCollectorUrl);
    connect(githubPage_, &GitHubPage::analyticsChosen, this, &MainWindow::pinAnalyticsUrl);
    connect(githubPage_, &GitHubPage::pushConfigRequested, this, &MainWindow::pushGithubConfig);
    connect(githubPage_, &GitHubPage::activityStarted, this, &MainWindow::beginBusy);
    connect(githubPage_, &GitHubPage::activityStep, this, &MainWindow::showActivity);
    connect(githubPage_, &GitHubPage::activityEnded, this, &MainWindow::endBusy);
    applyGithubServices();

    // --- En-tete : site + analyser + periode ---
    auto* topBar = new QHBoxLayout;
    topBar->setSpacing(8);
    topBar->addWidget(new QLabel("Site :"));
    siteSelector_ = new QComboBox;
    siteSelector_->setMinimumWidth(180);
    topBar->addWidget(siteSelector_);
    auto* syncBtn = new QPushButton("Télécharger les logs");
    syncBtn->setToolTip("Télécharger les nouveaux logs depuis le serveur (SFTP) puis analyser");
    connect(syncBtn, &QPushButton::clicked, this, &MainWindow::onSync);
    topBar->addWidget(syncBtn);
    auto* analyzeBtn = new QPushButton("Analyser");
    connect(analyzeBtn, &QPushButton::clicked, this, &MainWindow::onAnalyze);
    topBar->addWidget(analyzeBtn);
    analyticsButton_ = new QPushButton("Analyses avancées");
    analyticsButton_->setEnabled(false);
    analyticsButton_->setToolTip("morfAnalytics n'est pas disponible");
    connect(analyticsButton_, &QPushButton::clicked, this, [this] {
        const QString url = ensureAnalytics();
        if (!url.isEmpty()) {
            publishAnalytics();
            QDesktopServices::openUrl(QUrl(url + "/sitewatch"));
        }
    });
    topBar->addWidget(analyticsButton_);
    auto* coherenceBtn = new QPushButton("Cohérence");
    coherenceBtn->setToolTip("Contrôle de cohérence : o2switch, collecteur et cache (métadonnées seulement).");
    connect(coherenceBtn, &QPushButton::clicked, this, &MainWindow::onCoherenceCheck);
    topBar->addWidget(coherenceBtn);

    // « Tout synchroniser » : bouton a menu, deux modes (collecteur / direct).
    auto* syncAllBtn = new QToolButton;
    syncAllBtn->setText("Tout synchroniser");
    syncAllBtn->setToolTip("Mettre a jour tous les sites en une passe");
    syncAllBtn->setPopupMode(QToolButton::InstantPopup);
    auto* syncAllMenu = new QMenu(syncAllBtn);
    QAction* viaCol = syncAllMenu->addAction("Via morfCollector (copies locales du Pi)");
    connect(viaCol, &QAction::triggered, this, &MainWindow::syncAllViaCollector);
    QAction* viaSftp = syncAllMenu->addAction("En direct depuis l'hebergeur (SFTP)");
    connect(viaSftp, &QAction::triggered, this, &MainWindow::syncAllLocal);
    syncAllBtn->setMenu(syncAllMenu);
    topBar->addWidget(syncAllBtn);

    topBar->addStretch();

    topBar->addWidget(new QLabel("Période :"));
    fromDate_ = new QDateEdit;
    fromDate_->setDisplayFormat("dd/MM/yyyy");
    fromDate_->setCalendarPopup(true);
    fromDate_->setMinimumWidth(120);
    fromDate_->setDate(QDate::currentDate().addDays(-60));
    topBar->addWidget(fromDate_);
    topBar->addWidget(new QLabel("→"));
    toDate_ = new QDateEdit;
    toDate_->setDisplayFormat("dd/MM/yyyy");
    toDate_->setCalendarPopup(true);
    toDate_->setMinimumWidth(120);
    toDate_->setDate(QDate::currentDate());
    topBar->addWidget(toDate_);

    presetCombo_ = new QComboBox;
    presetCombo_->addItems({"Personnalisé", "Aujourd'hui", "Hier",
                            "7 derniers jours", "30 derniers jours",
                            "Ce mois-ci", "Mois dernier",
                            "Cette année", "Année dernière"});
    connect(presetCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onPresetChanged);
    topBar->addWidget(presetCombo_);
    auto* applyBtn = new QPushButton("Appliquer");
    applyBtn->setToolTip("Recalculer l'analyse pour la période choisie");
    connect(applyBtn, &QPushButton::clicked, this, &MainWindow::onAnalyze);
    topBar->addWidget(applyBtn);
    webLayout->addLayout(topBar);

    // --- Bannière intégrée (messages non bloquants) ---
    banner_ = new QFrame;
    banner_->setObjectName("banner");
    banner_->setVisible(false);
    auto* bannerRow = new QHBoxLayout(banner_);
    bannerRow->setContentsMargins(10, 8, 8, 8);
    bannerRow->setSpacing(8);
    bannerIcon_ = new QLabel;
    bannerIcon_->setObjectName("bannerIcon");
    bannerRow->addWidget(bannerIcon_, 0, Qt::AlignTop);
    bannerText_ = new QLabel;
    bannerText_->setObjectName("bannerText");
    bannerText_->setWordWrap(true);
    bannerText_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    bannerText_->setOpenExternalLinks(false);
    bannerRow->addWidget(bannerText_, 1);
    bannerAction_ = new QPushButton;
    bannerAction_->setObjectName("bannerAction");
    bannerAction_->setVisible(false);
    connect(bannerAction_, &QPushButton::clicked, this, [this] {
        // Copie locale : l'action peut réinitialiser bannerActionFn_ (via
        // hideBanner/showBanner) pendant son exécution.
        if (bannerActionFn_) { auto fn = bannerActionFn_; fn(); }
    });
    bannerRow->addWidget(bannerAction_, 0, Qt::AlignVCenter);
    bannerClose_ = new QToolButton;
    bannerClose_->setObjectName("bannerClose");
    bannerClose_->setText(icons::ch(icons::Glyph::Cross));
    bannerClose_->setToolTip("Masquer ce message");
    bannerClose_->setCursor(Qt::PointingHandCursor);
    connect(bannerClose_, &QToolButton::clicked, this, &MainWindow::hideBanner);
    bannerRow->addWidget(bannerClose_, 0, Qt::AlignTop);
    webLayout->addWidget(banner_);

    // --- Ligne permanente : site / periode / fichiers / taille ---
    metaHeader_ = new QLabel("Sélectionnez un site puis cliquez sur Analyser.");
    metaHeader_->setProperty("muted", true);
    webLayout->addWidget(metaHeader_);

    // --- Rangee de cartes KPI ---
    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    cards->addWidget(makeKpiCard(icons::Glyph::Chart,  "Total requêtes", "neutral", kTotal_));
    cards->addWidget(makeKpiCard(icons::Glyph::User,   "Humains",        "good",    kHumans_));
    cards->addWidget(makeKpiCard(icons::Glyph::Robot,  "Robots",         "neutral", kRobots_));
    cards->addWidget(makeKpiCard(icons::Glyph::Warn,   "Erreurs 404",    "warn404", k404_));
    cards->addWidget(makeKpiCard(icons::Glyph::Shield, "Erreurs 403",    "warn403", k403_));
    cards->addWidget(makeKpiCard(icons::Glyph::Ban,    "Erreurs 500",     "danger",  k500_));
    webLayout->addLayout(cards);

    // --- Onglets ---
    tabs_ = new QTabWidget;

    // Onglet Sites : supervision globale multi-sites.
    sitesTab_ = new QWidget;
    auto* sitesLayout = new QVBoxLayout(sitesTab_);
    sitesLayout->setSpacing(10);
    auto* sitesIntro = new QLabel(
        "Vue globale : identifier les sites nécessitant une attention avant l'analyse détaillée.");
    sitesIntro->setProperty("muted", true);
    sitesLayout->addWidget(sitesIntro);
    sitesTable_ = new QTableWidget;
    sitesTable_->setColumnCount(13);
    sitesTable_->setHorizontalHeaderLabels({
        "Site", "État", "Humains", "Robots", "Robots IA", "Google",
        "Erreurs 404", "Erreurs 500", "Attaques", "Activité WP",
        "Dernière synchronisation", "Points d'attention", "Action recommandée"
    });
    sitesTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sitesTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    sitesTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    sitesTable_->setAlternatingRowColors(true);
    sitesTable_->setShowGrid(false);
    sitesTable_->setWordWrap(false);
    sitesTable_->setTextElideMode(Qt::ElideRight);
    sitesTable_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    sitesTable_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    sitesTable_->verticalHeader()->setVisible(false);
    auto* sitesHeader = sitesTable_->horizontalHeader();
    sitesHeader->setSectionResizeMode(QHeaderView::Interactive);
    sitesHeader->setMinimumSectionSize(56);
    sitesHeader->setStretchLastSection(false);
    sitesHeader->setSectionsMovable(true);
    const QList<int> siteColumnWidths = {
        150, 125, 80, 80, 85, 80, 95, 95, 85, 100, 155, 260, 230
    };
    for (int c = 0; c < siteColumnWidths.size(); ++c)
        sitesTable_->setColumnWidth(c, siteColumnWidths[c]);
    sitesTable_->setSortingEnabled(true);
    sitesTable_->setToolTip(
        "Double-cliquer un site pour entrer dans son analyse détaillée. "
        "Les colonnes peuvent être redimensionnées depuis l'en-tête.");
    connect(sitesTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        auto* siteItem = sitesTable_->item(row, 0);
        if (!siteItem) return;
        const QString siteName = siteItem->data(Qt::UserRole + 1).toString();
        const int idx = siteSelector_->findText(siteName);
        if (idx < 0) return;
        siteSelector_->setCurrentIndex(idx);
        tabs_->setCurrentWidget(previousDetailTab_ ? previousDetailTab_ : healthTab_);
        onAnalyze();
    });
    sitesLayout->addWidget(sitesTable_, 1);
    sitesSummary_ = new QLabel("Synchroniser ou analyser pour afficher la synthèse multi-sites.");
    sitesSummary_->setWordWrap(true);
    sitesSummary_->setProperty("muted", true);
    sitesLayout->addWidget(sitesSummary_);
    tabs_->addTab(sitesTab_, "Sites");

    // Onglet Santé (en premier) : verdict global + indicateurs.
    healthTab_ = new QWidget;
    auto* healthLayout = new QVBoxLayout(healthTab_);
    healthLayout->setSpacing(12);
    verdictLabel_ = new QLabel("Lancez une analyse pour évaluer la santé du site.");
    verdictLabel_->setObjectName("verdict");
    verdictLabel_->setAlignment(Qt::AlignCenter);
    healthLayout->addWidget(verdictLabel_);
    auto* healthListWidget = new QWidget;
    healthList_ = new QVBoxLayout(healthListWidget);
    healthList_->setSpacing(8);
    healthLayout->addWidget(healthListWidget);
    healthLayout->addStretch();
    tabs_->addTab(healthTab_, "Santé");

    // Onglet Robots : arbre a gauche, donut + top robots a droite.
    robotsTab_ = new QWidget;
    auto* robotsLayout = new QHBoxLayout(robotsTab_);
    robotsLayout->setSpacing(12);

    robotsTree_ = new QTreeWidget;
    robotsTree_->setColumnCount(3);
    robotsTree_->setHeaderLabels({"Catégorie / Robot", "Requêtes", "%"});
    robotsTree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    robotsTree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    robotsTree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    robotsTree_->setRootIsDecorated(true);
    robotsLayout->addWidget(robotsTree_, 2);

    auto* rightCol = new QVBoxLayout;
    rightCol->setSpacing(12);

    // Panneau donut.
    donutPanel_ = new QFrame;
    donutPanel_->setObjectName("panel");
    auto* donutLayout = new QVBoxLayout(donutPanel_);
    auto* donutTitle = new QLabel("Répartition par catégorie");
    donutTitle->setProperty("panelTitle", true);
    donutLayout->addWidget(donutTitle);
    donutLayout->addStretch();            // remplace par le donut a l'analyse
    rightCol->addWidget(donutPanel_, 3);

    // Panneau top robots.
    auto* topPanel = new QFrame;
    topPanel->setObjectName("panel");
    auto* topLayout = new QVBoxLayout(topPanel);
    auto* topTitle = new QLabel("Top robots (toutes catégories)");
    topTitle->setProperty("panelTitle", true);
    topLayout->addWidget(topTitle);
    topRobotsTable_ = new QTableWidget;
    topRobotsTable_->setColumnCount(3);
    topRobotsTable_->horizontalHeader()->setVisible(false);
    topRobotsTable_->verticalHeader()->setVisible(false);
    topRobotsTable_->setShowGrid(false);
    topRobotsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    topRobotsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    topRobotsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    topRobotsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    topLayout->addWidget(topRobotsTable_);
    rightCol->addWidget(topPanel, 2);

    robotsLayout->addLayout(rightCol, 3);
    tabs_->addTab(robotsTab_, "Robots");

    securityTable_ = makeTable("Tentative d'attaque / Erreur", "Occurrences");
    activityTable_ = makeTable3("Activité WordPress légitime", "Requêtes", "%");
    pagesTable_    = makeTable("Page", "Vues");
    referersTable_ = makeTable("Provenance", "Requêtes");
    // Colonnes ajoutees : part de ressources (images, CSS...) et type de provenance.
    referersTable_->setColumnCount(4);
    referersTable_->setHorizontalHeaderLabels({"Provenance", "Requêtes", "Dont ressources", "Type"});
    referersTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    referersTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    attackedTable_ = makeTable("URL attaquée / 404", "Occurrences");

    tabs_->addTab(securityTable_, "Sécurité");
    tabs_->addTab(activityTable_, "Activité WP");
    tabs_->addTab(pagesTable_,    "Top pages");
    tabs_->addTab(referersTable_, "Référents");

    // Onglet URLs : catégorie d'affichage + tableau.
    urlsTab_ = new QWidget;
    auto* attackedLayout = new QVBoxLayout(urlsTab_);
    auto* filterRow = new QHBoxLayout;
    filterRow->addWidget(new QLabel("Affichage :"));
    urlFilter_ = new QComboBox;
    urlFilter_->addItems({"Toutes les URL", "Attaques probables",
                          "Fonctionnement WordPress", "Erreurs 404", "Requêtes système"});
    urlFilter_->setCurrentIndex(1);   // "Attaques probables" par défaut
    connect(urlFilter_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { fillUrls(); });
    filterRow->addWidget(urlFilter_);
    filterRow->addStretch();
    attackedLayout->addLayout(filterRow);
    attackedLayout->addWidget(attackedTable_);
    tabs_->addTab(urlsTab_, "URLs");

    // Chaque onglet tabulaire est interactif : double-clic = fenêtre de détail,
    // clic droit = copier / exporter la ou les ligne(s) sélectionnée(s).
    wireDetailTable(pagesTable_,    DetailSource::Url);      // Top pages
    wireDetailTable(attackedTable_, DetailSource::Url);      // URLs
    wireDetailTable(referersTable_, DetailSource::Referer);  // Référents
    wireDetailTable(securityTable_, DetailSource::Attack);   // Sécurité
    wireDetailTable(activityTable_, DetailSource::Normal);   // Activité WP

    // Onglet graphiques.
    chartTab_ = new QWidget;
    auto* chartLayout = new QVBoxLayout(chartTab_);
    chartSelector_ = new QComboBox;
    chartSelector_->addItems({
        "Évolution du trafic (humains / robots)",
        "Évolution des robots IA",
        "Évolution des robots SEO",
        "Évolution des erreurs 404",
        "Évolution de l'activité WordPress",
        "Évolution des tentatives d'attaque",
    });
    connect(chartSelector_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onChartChanged);
    chartLayout->addWidget(chartSelector_);
    chartLayout->addStretch();
    tabs_->addTab(chartTab_, "Graphiques");

    // Onglet Recherche : barre de recherche + résultats.
    auto* searchTab = new QWidget;
    auto* searchLayout = new QVBoxLayout(searchTab);
    auto* searchBar = new QHBoxLayout;
    searchEdit_ = new QLineEdit;
    searchEdit_->setPlaceholderText("IP, URL, robot, date (2026-07-06) ou code HTTP…");
    auto* searchBtn = new QPushButton("Rechercher");
    connect(searchEdit_, &QLineEdit::returnPressed, this, &MainWindow::onSearch);
    connect(searchBtn, &QPushButton::clicked, this, &MainWindow::onSearch);
    searchBar->addWidget(searchEdit_);
    searchBar->addWidget(searchBtn);
    searchLayout->addLayout(searchBar);
    searchInfo_ = new QLabel;
    searchInfo_->setProperty("muted", true);
    searchLayout->addWidget(searchInfo_);
    searchTable_ = new QTableWidget;
    searchTable_->setColumnCount(7);
    searchTable_->setHorizontalHeaderLabels(
        {"Date", "Heure", "IP", "Code", "Méthode", "URL", "User-Agent"});
    searchTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    searchTable_->verticalHeader()->setVisible(false);
    searchTable_->setShowGrid(false);
    searchTable_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    searchTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    searchTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    searchTable_->setContextMenuPolicy(Qt::CustomContextMenu);
    searchTable_->setToolTip("Double-cliquez une ligne pour le détail de l'URL • "
                             "clic droit : copier / exporter la sélection");
    // Double-clic sur un résultat -> détail de l'URL de la ligne (colonne 5).
    connect(searchTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (auto* it = searchTable_->item(row, 5)) showUrlDetail(it->text());
    });
    // Clic droit : copier / exporter les lignes brutes sélectionnées.
    connect(searchTable_, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        std::vector<int> rows;
        for (const auto& idx : searchTable_->selectionModel()->selectedRows())
            rows.push_back(idx.row());
        if (rows.empty()) return;
        std::sort(rows.begin(), rows.end());
        QMenu menu(this);
        QAction* copyAct = menu.addAction(QString("Copier (%1 ligne(s))").arg(rows.size()));
        QAction* csvAct  = menu.addAction("Exporter en CSV…");
        QAction* chosen  = menu.exec(searchTable_->viewport()->mapToGlobal(p));
        if (!chosen) return;

        const int cols = searchTable_->columnCount();
        auto cell = [&](int r, int c) {
            return searchTable_->item(r, c) ? searchTable_->item(r, c)->text() : QString();
        };
        if (chosen == copyAct) {
            QStringList head;
            for (int c = 0; c < cols; ++c)
                head << searchTable_->horizontalHeaderItem(c)->text();
            QString text = head.join('\t') + "\n";
            for (int r : rows) {
                QStringList cells;
                for (int c = 0; c < cols; ++c) cells << cell(r, c);
                text += cells.join('\t') + "\n";
            }
            QApplication::clipboard()->setText(text);
        } else {
            auto field = [](QString v) {
                if (v.contains(',') || v.contains('"') || v.contains('\n')) {
                    v.replace("\"", "\"\""); v = "\"" + v + "\"";
                }
                return v;
            };
            QStringList head;   // en-têtes CSV internationaux (sans accents)
            for (int c = 0; c < cols; ++c)
                head << urlreport::deaccent(searchTable_->horizontalHeaderItem(c)->text());
            QString csv = head.join(',') + "\n";
            for (int r : rows) {
                QStringList cells;
                for (int c = 0; c < cols; ++c) cells << field(cell(r, c));
                csv += cells.join(',') + "\n";
            }
            urlreport::saveCsv(this, "recherche.csv", csv);
        }
    });
    tabs_->addTab(searchTab, "Recherche");

    // Onglet « Copies locales » : archives conservées par morfCollector.
    buildCopiesTab();

    // Affichage → Aller à : un raccourci vers chaque onglet, pour que tout soit
    // atteignable au clavier / depuis les menus, pas seulement en cliquant.
    affichage->addSeparator();
    QMenu* goMenu = affichage->addMenu("Aller à");
    for (int i = 0; i < tabs_->count(); ++i) {
        QAction* a = goMenu->addAction(tabs_->tabText(i));
        connect(a, &QAction::triggered, this, [this, i] { tabs_->setCurrentIndex(i); });
    }
    previousDetailTab_ = healthTab_;
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
        QWidget* current = tabs_->widget(index);
        if (current && current != sitesTab_) previousDetailTab_ = current;
    });

    webLayout->addWidget(tabs_);
    setCentralWidget(central);

    // --- Barre de statut ---
    statusBar()->showMessage("Prêt.");
    // Activite en cours, dans la barre du bas : elle n'occupe aucune place dans la page, donc
    // rien ne se decale quand un travail commence. Le symbole tournant reste visible quel que
    // soit le theme (une barre « indeterminee » ne se dessine pas avec la feuille de style de
    // l'application) ; la barre n'apparait que lorsque l'avancement est connu.
    busyRow_ = new QWidget;
    auto* busyLayout = new QHBoxLayout(busyRow_);
    busyLayout->setContentsMargins(0, 0, 0, 0);
    progressBar_ = new QProgressBar;
    progressBar_->setFixedSize(220, 16);
    progressBar_->setRange(0, 100);
    progressBar_->setVisible(false);
    busyLayout->addWidget(progressBar_);
    busyLabel_ = new QLabel;
    busyLabel_->setTextFormat(Qt::PlainText);
    busyLayout->addWidget(busyLabel_);
    busyLayout->addStretch();
    busyRow_->setVisible(false);
    statusBar()->addPermanentWidget(busyRow_, 1);   // barre a gauche, texte a sa suite
    busyTimer_ = new QTimer(this);
    busyTimer_->setInterval(140);
    connect(busyTimer_, &QTimer::timeout, this, [this] { ++busyFrame_; updateActivity(); });
    statusRight_ = new QLabel;
    statusBar()->addPermanentWidget(statusRight_);

    // Les graphiques (QChart) ne sont pas couverts par le QSS : on les
    // reconstruit au changement de thème pour ré-accorder textes et séparateurs.
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        if (lastStats_.totalRequests > 0) {
            rebuildDonut(lastStats_);
            rebuildChart();
        }
    });
}

const SiteConfig* MainWindow::currentSite() const {
    const QString name = siteSelector_->currentText();
    for (const auto& s : config_.sites)
        if (QString::fromStdString(s.name) == name) return &s;
    return nullptr;
}

SiteConfig* MainWindow::currentSiteMutable() {
    const QString name = siteSelector_->currentText();
    for (auto& s : config_.sites)
        if (QString::fromStdString(s.name) == name) return &s;
    return nullptr;
}

// Force la ré-application de la feuille de style après un changement de
// propriété dynamique (level="…"), sinon Qt ne recalcule pas les couleurs.
static void repolish(QWidget* w) {
    if (!w) return;
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

void MainWindow::showBanner(BannerLevel level, const QString& html,
                            const QString& actionText,
                            std::function<void()> onAction) {
    const char* levelName = "info";
    icons::Glyph glyph = icons::Glyph::CircleInfo;
    switch (level) {
        case BannerLevel::Success: levelName = "success"; glyph = icons::Glyph::CircleCheck;  break;
        case BannerLevel::Warning: levelName = "warn";    glyph = icons::Glyph::Warn;         break;
        case BannerLevel::Error:   levelName = "error";   glyph = icons::Glyph::CrossCircle;  break;
        case BannerLevel::Info:    levelName = "info";    glyph = icons::Glyph::CircleInfo;   break;
    }
    banner_->setProperty("level", levelName);
    bannerText_->setProperty("level", levelName);
    bannerIcon_->setProperty("level", levelName);
    bannerIcon_->setText(icons::ch(glyph));
    bannerText_->setText(html);

    bannerActionFn_ = std::move(onAction);
    const bool hasAction = !actionText.isEmpty() && bannerActionFn_;
    bannerAction_->setVisible(hasAction);
    if (hasAction) bannerAction_->setText(actionText);

    repolish(banner_);
    repolish(bannerText_);
    repolish(bannerIcon_);
    banner_->setVisible(true);
}

void MainWindow::hideBanner() {
    banner_->setVisible(false);
    bannerActionFn_ = nullptr;
}

void MainWindow::applySuggestedFilter(const QString& filter) {
    SiteConfig* site = currentSiteMutable();
    if (!site) return;
    site->logMatch = filter.toStdString();

    std::string saveErr;
    if (!Config::save(configFilePath().toStdString(), config_, saveErr)) {
        showBanner(BannerLevel::Error,
            "Impossible d'enregistrer le filtre : " +
            QString::fromStdString(saveErr).toHtmlEscaped());
        return;
    }
    // Le filtre est enregistré : on relance la synchronisation, qui va cette
    // fois retenir les bons fichiers puis les télécharger.
    onSync();
}

QString MainWindow::configFilePath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(dir);
    return dir + "/config.json";
}

void MainWindow::populateSiteSelector() {
    const QString previous = siteSelector_->currentText();
    siteSelector_->clear();
    for (const auto& site : config_.sites)
        siteSelector_->addItem(QString::fromStdString(site.name));
    const int idx = siteSelector_->findText(previous);
    if (idx >= 0) siteSelector_->setCurrentIndex(idx);
}

void MainWindow::loadConfiguration() {
    const QString path = configFilePath();

    // Migration : si rien à l'emplacement standard, on récupère un ancien
    // config.json (dossier de l'exe, dossier parent, ou dossier courant).
    if (!QFileInfo::exists(path)) {
        const QStringList legacy = {
            QApplication::applicationDirPath() + "/config.json",
            QApplication::applicationDirPath() + "/../config.json",
            QStringLiteral("config.json")
        };
        for (const QString& old : legacy)
            if (QFileInfo::exists(old)) { QFile::copy(old, path); break; }
    }

    std::string err;
    if (!Config::load(path.toStdString(), config_, err)) {
        configError_ = QString::fromStdString(err);
        statusBar()->showMessage(
            "Aucune configuration - menu Fichier → Configuration… pour la créer.");
        return;
    }
    configError_.clear();
    populateSiteSelector();
    refreshSitesOverview();
    applyGithubServices();
    if (config_.sites.empty())
        statusBar()->showMessage("Aucun site défini - Fichier → Configuration…");
}

void MainWindow::onOpenSettings() {
    // URL déjà connue (endpoint configuré ou captée par l'écouteur permanent) :
    // le dialogue s'en sert sans jamais relancer de découverte.
    const QString known = config_.collectorUrl.empty()
        ? collectorUrl_ : QString::fromStdString(config_.collectorUrl);
    SettingsDialog dlg(config_, known, collectorSeen_, analyticsSeen_, this);
    if (dlg.exec() != QDialog::Accepted) return;

    config_ = dlg.result();
    const bool pushRequested = dlg.pushRequested();
    std::string err;
    if (!Config::save(configFilePath().toStdString(), config_, err)) {
        QMessageBox::warning(this, "Configuration", QString::fromStdString(err));
        return;
    }
    // Recharger depuis le disque : les UUID des sites nouvellement ajoutés sont
    // attribués et persistés à l'enregistrement ; on les récupère en mémoire.
    Config reloaded; std::string lerr;
    if (Config::load(configFilePath().toStdString(), reloaded, lerr))
        config_ = reloaded;
    configError_.clear();
    populateSiteSelector();
    refreshSitesOverview();
    if (githubPage_) {
        applyGithubServices();
        githubPage_->refresh();
    }
    statusBar()->showMessage("Configuration enregistrée : " + configFilePath());

    // Envoi explicite de la configuration à morfCollector (bouton dédié).
    // On pousse à CHAQUE collecteur vu (redondance d'archive « les deux collectent »).
    if (pushRequested) {
        const QStringList all = knownCollectorUrls();
        const QString readUrl = ensureCollector(3000);
        if (all.isEmpty()) {
            showBanner(BannerLevel::Warning,
                "Configuration enregistrée, mais <b>aucun morfCollector détecté</b> "
                "pour lui envoyer la configuration. Renseignez son adresse dans "
                "l'onglet morfCollector, ou vérifiez qu'il tourne.");
            return;
        }
        pushConfigToCollectors(all, readUrl, [this, all, readUrl](const collectorsync::SyncResult& r) {
        if (!r.ok) {
            showBanner(BannerLevel::Error, "Envoi refusé : " + r.error.toHtmlEscaped());
            if (githubPage_)
                githubPage_->setNotice(QStringLiteral("Envoi de config refusé : ") + r.error);
        } else {
            int ghFollowed = 0;
            if (config_.github.enabled) {
                for (const GitHubRepoConfig& repo : config_.github.repositories) {
                    if (repo.enabled)
                        ++ghFollowed;
                }
            }
            const QString ok = QString(
                "<b>Configuration envoyée à morfCollector</b> (%1 collecteur(s), "
                "révision %2, %3 site(s), %4 dépôt(s) GitHub). Lecture : %5")
                .arg(all.size()).arg(r.revision).arg(config_.sites.size()).arg(ghFollowed)
                .arg(readUrl.toHtmlEscaped());
            showBanner(BannerLevel::Success, ok);
            if (githubPage_)
                githubPage_->setNotice(
                    QStringLiteral("Configuration envoyée (%1). Collecteur lu : %2")
                        .arg(all.size()).arg(readUrl));
        }
        });
    }
}

void MainWindow::onPresetChanged() {
    const QDate today = QDate::currentDate();
    QDate from = fromDate_->date(), to = today;
    switch (presetCombo_->currentIndex()) {
        case 0: return;                                            // Personnalisé
        case 1: from = today; break;                               // Aujourd'hui
        case 2: from = today.addDays(-1); to = today.addDays(-1); break; // Hier
        case 3: from = today.addDays(-7); break;                   // 7 jours
        case 4: from = today.addDays(-30); break;                  // 30 jours
        case 5: from = QDate(today.year(), today.month(), 1); break; // Ce mois
        case 6: {                                                  // Mois dernier
            QDate firstThis(today.year(), today.month(), 1);
            to = firstThis.addDays(-1);
            from = QDate(to.year(), to.month(), 1);
            break;
        }
        case 7: from = QDate(today.year(), 1, 1); break;           // Cette annee
        case 8: from = QDate(today.year() - 1, 1, 1);              // Annee derniere
                to = QDate(today.year() - 1, 12, 31); break;
    }
    fromDate_->setDate(from);
    toDate_->setDate(to);
}

bool MainWindow::whitelistSsh(const SiteConfig& site, QString& error) {
    // Sans jeton d'API, on ne fait rien : l'utilisateur autorise son IP à la main.
    if (site.cpanelToken.empty()) return true;

    QNetworkAccessManager nam;

    // Requête GET synchrone bornée (délai 15 s, saisie ignorée pendant l'attente).
    auto syncGet = [&nam](const QNetworkRequest& req, QByteArray& body) {
        return netpump::boundedGet(nam, req, body);
    };

    // 1. IP publique courante.
    QByteArray ipBody;
    if (syncGet(QNetworkRequest(QUrl("https://api.ipify.org")), ipBody) != QNetworkReply::NoError) {
        error = "Impossible de déterminer l'IP publique (api.ipify.org).";
        return false;
    }
    const QString ip = QString::fromUtf8(ipBody).trimmed();

    // 2. Ajout de l'IP à la liste blanche SSH (port 22) via l'API cPanel.
    QUrl url(QString("https://%1:2083/execute/SshWhitelist/add")
                 .arg(QString::fromStdString(site.host)));
    QUrlQuery q;
    q.addQueryItem("address", ip);
    q.addQueryItem("port", "22");
    url.setQuery(q);

    QNetworkRequest req(url);
    const QByteArray auth = "cpanel " +
        QByteArray::fromStdString(site.user) + ":" + QByteArray::fromStdString(site.cpanelToken);
    req.setRawHeader("Authorization", auth);

    QByteArray body;
    if (syncGet(req, body) != QNetworkReply::NoError) {
        error = "Autorisation pare-feu refusée (jeton d'API invalide ?).";
        return false;
    }
    // cPanel renvoie du JSON : status=1 en cas de succès.
    QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject() && doc.object().value("status").toInt() != 1) {
        error = "Réponse cPanel : " + QString::fromUtf8(body).left(200);
        return false;
    }

    // Laisse le temps à la règle de se propager (o2switch : jusqu'à ~35 s).
    netpump::pause(4000);
    return true;
}

// ---- Synchronisations lancees a la main : en arriere-plan ---------------------------------
// Le telechargement SFTP (connexion, liste, copie) et « Tout synchroniser » ne bloquent plus la
// fenetre : le fil de travail fait le reseau et les fichiers, l'interface affiche l'etape, une
// progression et les bannieres de resultat. Une seule synchronisation a la fois (syncBusy_) :
// elles partagent l'etat du collecteur et le cache.

// Resultat d'un telechargement SFTP calcule en arriere-plan (aucun widget n'y est touche).
struct SftpOutcome {
    enum class Kind { Done, WhitelistFailed, ConnectFailed, ListFailed, NoFiles, NoneMatch } kind = Kind::Done;
    QString detail;                       // erreur technique
    int downloaded = 0, skipped = 0, ignored = 0, failed = 0;
    int updated = 0;                      // parmi downloaded : fichier deja en cache mais dont la taille a change
    int totalGz = 0;                     // NoneMatch : fichiers presents mais filtres
    bool suggestionValid = false;
    QString suggestionFilter;
    int suggestionMatch = 0;
};

void MainWindow::postProgress(int percent) {
    QMetaObject::invokeMethod(this, [this, percent] {
        progressBar_->setValue(percent);
        progressBar_->setVisible(true);
    }, Qt::QueuedConnection);
}

void MainWindow::sftpWork(SftpOutcome& out, const SiteConfig& site, const std::string& cacheRoot) {
    // Etape prealable : autoriser l'IP courante sur le pare-feu o2switch (jeton cPanel).
    if (!site.cpanelToken.empty()) {
        postStatus("Autorisation du pare-feu o2switch (API cPanel) …");
        QString wlErr;
        if (!whitelistSsh(site, wlErr)) {
            out.kind = SftpOutcome::Kind::WhitelistFailed;
            out.detail = wlErr;
            return;
        }
    }
    postStatus("Connexion SFTP à " + QString::fromStdString(site.host) + " …");
    SftpClient client;
    std::string err;
    if (!client.connect(site, err)) {
        out.kind = SftpOutcome::Kind::ConnectFailed;
        out.detail = QString::fromStdString(err);
        return;
    }
    // 1re connexion a ce serveur : memoriser l'empreinte de sa cle d'hote (TOFU). L'ecriture
    // de config_ se fait dans le fil de l'interface, jamais depuis ce fil de travail.
    if (site.hostKeySha256.empty() && !client.observedHostKey().empty()) {
        const std::string siteId = site.id;
        const std::string fp = client.observedHostKey();
        QMetaObject::invokeMethod(this, [this, siteId, fp] {
            for (SiteConfig& s : config_.sites) {
                if (s.id != siteId || !s.hostKeySha256.empty()) continue;
                s.hostKeySha256 = fp;
                std::string saveErr;
                Config::save(configFilePath().toStdString(), config_, saveErr);
            }
        }, Qt::QueuedConnection);
    }
    auto remote = client.listLogs(site.remoteLogDir, err);
    if (remote.empty() && !err.empty()) {
        client.disconnect();
        out.kind = SftpOutcome::Kind::ListFailed;
        out.detail = QString::fromStdString(err);
        return;
    }

    // Diagnostic : le dossier contient-il des logs, et correspondent-ils au site (filtre/domaine) ?
    // On distingue « rien » de « presents mais filtres ».
    std::vector<std::string> remoteNames;
    remoteNames.reserve(remote.size());
    for (const auto& rf : remote) remoteNames.push_back(rf.name);
    const logdiscovery::Report diag = logdiscovery::analyze(remoteNames, site);
    if (diag.outcome == logdiscovery::Outcome::NoFilesInDir) {
        client.disconnect();
        out.kind = SftpOutcome::Kind::NoFiles;
        return;
    }
    if (diag.outcome == logdiscovery::Outcome::NoneMatch) {
        client.disconnect();
        out.kind = SftpOutcome::Kind::NoneMatch;
        out.totalGz = diag.totalGz;
        out.suggestionValid = diag.suggestion.valid;
        out.suggestionFilter = QString::fromStdString(diag.suggestion.filter);
        out.suggestionMatch = diag.suggestion.wouldMatch;
        return;
    }

    // 1er passage : ne retenir que les logs de CE site (filtre domaine) et non deja presents en
    // cache avec la meme taille.
    CacheManager cache(cacheRoot);
    const std::string dir = cache.siteDir(site.name);
    std::vector<SftpClient::RemoteFile> toDownload;
    unsigned long long grandTotal = 0;
    for (const auto& rf : remote) {
        if (!fileBelongsToSite(rf.name, site.name, site.logMatch)) { ++out.ignored; continue; }
        std::error_code ec;
        const std::string local = dir + "/" + rf.name;
        const bool cached = fs::exists(local, ec);
        if (cached && fs::file_size(local, ec) == rf.size) { ++out.skipped; continue; }
        if (cached) ++out.updated;   // meme nom, taille differente : l'hebergeur a complete le fichier
        toDownload.push_back(rf);
        grandTotal += rf.size;
    }

    // 2e passage : telechargement avec progression globale (en octets). Chaque fichier est ecrit
    // sous un nom temporaire puis renomme : une analyse ne lit jamais un .gz a moitie ecrit.
    unsigned long long doneBase = 0;
    int lastPercent = -1;
    for (const auto& rf : toDownload) {
        if (cancel_) break;
        postStatus(QString("Téléchargement de %1 …").arg(QString::fromStdString(rf.name)));
        const std::string local = dir + "/" + rf.name;
        const std::string tmp = local + ".part";
        const std::string remotePath = site.remoteLogDir + "/" + rf.name;
        const bool ok = client.download(remotePath, tmp, err, rf.size,
            [&](uint64_t received, uint64_t) {
                const unsigned long long overall = doneBase + received;
                const int p = grandTotal ? static_cast<int>(overall * 100ULL / grandTotal) : 100;
                if (p != lastPercent) { lastPercent = p; postProgress(p); }
            });
        std::error_code ec;
        if (ok) fs::rename(tmp, local, ec);
        if (ok && !ec) ++out.downloaded;
        else { ++out.failed; fs::remove(tmp, ec); }
        doneBase += rf.size;
    }
    client.disconnect();
}

void MainWindow::startSftpSync(const SiteConfig& siteIn, bool analyzeAfter, std::function<void()> done) {
    hideBanner();   // repartir d'un etat propre a chaque tentative
    if (syncBusy_) {
        statusBar()->showMessage("Une synchronisation est déjà en cours.", 5000);
        return;
    }
    syncBusy_ = true;
    const SiteConfig site = siteIn;   // copie : le fil de travail ne lit jamais config_
    const QString siteLabel = QString::fromStdString(site.name).toHtmlEscaped();

    auto out = std::make_shared<SftpOutcome>();
    const std::string cacheRoot = config_.cacheRoot;
    beginBusy("Connexion SFTP à " + QString::fromStdString(site.host) + " …");

    runInBackground([this, out, site, cacheRoot] { sftpWork(*out, site, cacheRoot); },
                    [this, out, site, siteLabel, analyzeAfter, done] {
        endBusy();
        syncBusy_ = false;
        const SftpOutcome& o = *out;
        using K = SftpOutcome::Kind;
        bool analyse = false;

        if (o.kind == K::WhitelistFailed) {
            statusBar()->showMessage("Échec de l'autorisation pare-feu.");
            showBanner(BannerLevel::Error,
                "<b>Pare-feu o2switch : autorisation refusée.</b><br>"
                "Vérifiez le <b>jeton d'API cPanel</b> dans la configuration du site. "
                "Détail : " + o.detail.toHtmlEscaped());
        } else if (o.kind == K::ConnectFailed) {
            statusBar()->showMessage("Échec de la connexion SFTP.");
            showBanner(BannerLevel::Error,
                "<b>Connexion SFTP impossible</b> à " + QString::fromStdString(site.host).toHtmlEscaped() + ".<br>"
                "Vérifiez l'hôte, l'utilisateur et le mot de passe (ou la clé SSH). "
                "Détail : " + o.detail.toHtmlEscaped());
        } else if (o.kind == K::ListFailed) {
            statusBar()->showMessage("Dossier distant illisible.");
            showBanner(BannerLevel::Error,
                "<b>Dossier distant illisible :</b> " + QString::fromStdString(site.remoteLogDir).toHtmlEscaped() + ".<br>"
                "Vérifiez le chemin « Dossier distant des logs » dans la configuration. "
                "Détail : " + o.detail.toHtmlEscaped());
        } else if (o.kind == K::NoFiles) {
            statusBar()->showMessage("Aucun log sur le serveur.");
            showBanner(BannerLevel::Warning,
                "<b>Aucun log (.gz) dans le dossier distant</b> " +
                QString::fromStdString(site.remoteLogDir).toHtmlEscaped() + ".<br>"
                "Vérifiez le dossier des logs, ou attendez la rotation des logs de "
                "votre hébergeur (les fichiers compressés apparaissent souvent le lendemain).");
        } else if (o.kind == K::NoneMatch) {
            statusBar()->showMessage("Aucun fichier ne correspond au filtre.");
            const QString current = site.logMatch.empty()
                ? QStringLiteral("détection automatique")
                : QStringLiteral("« %1 »").arg(QString::fromStdString(site.logMatch).toHtmlEscaped());
            QString msg = QString("<b>%1 fichier(s) présent(s) sur le serveur, mais aucun ne "
                                  "correspond au filtre actuel (%2).</b>").arg(o.totalGz).arg(current);
            if (o.suggestionValid) {
                const QString filter = o.suggestionFilter;
                msg += QString("<br>SiteWatch a détecté un préfixe commun : <b>%1</b> (%2 fichier(s)).")
                           .arg(filter.toHtmlEscaped()).arg(o.suggestionMatch);
                showBanner(BannerLevel::Warning, msg, "Utiliser ce filtre : " + filter,
                           [this, filter] { applySuggestedFilter(filter); });
            } else {
                msg += "<br>Renseignez le champ <b>Filtre des logs (avancé)</b> dans "
                       "la configuration du site pour cibler les bons fichiers.";
                showBanner(BannerLevel::Warning, msg);
            }
        } else {
            statusBar()->showMessage(
                QString("SFTP : %1 téléchargé(s), %2 en cache, %3 autre(s) domaine(s) ignoré(s)%4.")
                    .arg(o.downloaded).arg(o.skipped).arg(o.ignored)
                    .arg(o.failed ? QString(", %1 échec(s)").arg(o.failed) : QString()));
            if (o.failed > 0 && o.downloaded == 0) {
                showBanner(BannerLevel::Error,
                    QString("<b>Échec du téléchargement</b> pour %1. Réessayez ou vérifiez la connexion.").arg(siteLabel));
            } else if (o.downloaded > 0) {
                // Un log mensuel qui grossit garde son nom : le dire, sinon « nouveau fichier » est trompeur.
                const int fresh = o.downloaded - o.updated;
                QString msg = QString("<b>%1 : données mises à jour.</b> ").arg(siteLabel);
                if (o.updated) msg += QString("%1 fichier(s) complété(s) (taille modifiée). ").arg(o.updated);
                if (fresh > 0) msg += QString("%1 nouveau(x) fichier(s). ").arg(fresh);
                if (o.skipped) msg += QString("%1 inchangé(s).").arg(o.skipped);
                if (o.failed)  msg += QString(" %1 échec(s).").arg(o.failed);
                showBanner(BannerLevel::Success, msg);
            } else {
                showBanner(BannerLevel::Success,
                    QString("<b>%1 : rien de nouveau chez l'hébergeur.</b> Aucun fichier ajouté ni agrandi depuis la dernière synchronisation (%2 en cache).")
                        .arg(siteLabel).arg(o.skipped));
            }
            analyse = true;
        }

        if (analyse && analyzeAfter) {
            // L'analyse porte sur le site selectionne : on selectionne celui qui vient d'etre synchronise.
            const int idx = siteSelector_->findText(QString::fromStdString(site.name));
            if (idx >= 0) siteSelector_->setCurrentIndex(idx);
            onAnalyze();   // analyse immediate des logs mis a jour (calcul en arriere-plan)
        }
        refreshSitesOverview();
        if (analyse) tabs_->setCurrentWidget(sitesTab_);
        if (done) done();
    });
}

void MainWindow::onSync() {
    if (!configError_.isEmpty() || config_.sites.empty()) {
        hideBanner();
        showBanner(BannerLevel::Error,
            "Aucune configuration valide. Ouvrez <b>Fichier → Configuration…</b> "
            "pour renseigner au moins un site.");
        return;
    }
    const SiteConfig* site = currentSite();
    if (!site) return;
    startSftpSync(*site, /*analyzeAfter=*/true, {});
}

// « Tout synchroniser » via le collecteur : memes etapes que le rattrapage d'ouverture (config
// poussee a chaque collecteur, copies recopiees), en arriere-plan, avec remise de tous les secrets.
void MainWindow::syncAllViaCollector() {
    hideBanner();
    if (!configError_.isEmpty() || config_.sites.empty()) {
        showBanner(BannerLevel::Error, "Aucune configuration valide.");
        return;
    }
    if (syncBusy_) {
        statusBar()->showMessage("Une synchronisation est déjà en cours.", 5000);
        return;
    }
    const QStringList all = knownCollectorUrls();
    const QString url = ensureCollector(3000);   // source de LECTURE (fillCache)
    if (all.isEmpty() || url.isEmpty()) {
        showBanner(BannerLevel::Warning,
            "<b>Aucun morfCollector détecté</b> sur le réseau.<br>"
            "Utilisez « Tout synchroniser → En direct (SFTP) » pour télécharger "
            "directement depuis l'hébergeur.");
        return;
    }
    syncBusy_ = true;

    auto w = std::make_shared<CollectorWork>();
    w->cfg = config_;
    w->cfgPath = configFilePath();
    w->all = all;
    w->pinnedRead = url;
    w->force = true;
    w->withGithub = false;
    runCollectorWork(w, "Synchronisation avec morfCollector…", [this, w] {
        syncBusy_ = false;
        if (!w->r.ok) {
            showBanner(BannerLevel::Error, "Synchronisation refusée : " + w->r.error.toHtmlEscaped());
            return;
        }
        QString msg = QString("<b>morfCollector : %1 fichier(s) copié(s) dans le cache</b> "
                              "(%2 déjà à jour).").arg(w->totalDl).arg(w->totalSkip);
        if (!w->r.removedLabels.isEmpty())
            msg += QString("<br>%1 site(s) retiré(s) : copies conservées sur le Pi, non effacées.")
                       .arg(w->r.removedLabels.size());
        if (!w->problems.isEmpty())
            msg += "<br>Problème pour : " + w->problems.join(", ").toHtmlEscaped();
        showBanner(w->problems.isEmpty() ? BannerLevel::Success : BannerLevel::Warning, msg);
        onAnalyze();
        refreshSitesOverview();
    });
}

// « Tout synchroniser » en direct : un site apres l'autre, chacun en arriere-plan. Chaque
// synchronisation rappelle la suivante a sa fin ; la fenetre reste utilisable entre-temps.
void MainWindow::syncAllLocal() {
    hideBanner();
    if (!configError_.isEmpty() || config_.sites.empty()) {
        showBanner(BannerLevel::Error, "Aucune configuration valide.");
        return;
    }
    if (syncBusy_) {
        statusBar()->showMessage("Une synchronisation est déjà en cours.", 5000);
        return;
    }
    const int n = siteSelector_->count();
    const int keep = siteSelector_->currentIndex();
    // La fonction ne garde qu'un pointeur faible sur elle-meme : les rappels de fin tiennent la
    // reference forte (pas de cycle, pas de fuite).
    auto step = std::make_shared<std::function<void(int)>>();
    *step = [this, weak = std::weak_ptr<std::function<void(int)>>(step), n, keep](int i) {
        auto self = weak.lock();
        if (!self) return;
        if (i >= n) {
            if (keep >= 0 && keep < n) siteSelector_->setCurrentIndex(keep);
            showBanner(BannerLevel::Success,
                QString("<b>Tout synchroniser (SFTP) terminé</b> : %1 site(s) traité(s).").arg(n));
            return;
        }
        siteSelector_->setCurrentIndex(i);
        const SiteConfig* s = currentSite();
        if (!s) { (*self)(i + 1); return; }
        startSftpSync(*s, /*analyzeAfter=*/true, [self, i] { (*self)(i + 1); });
    };
    (*step)(0);
}


// --- Intégration morfCollector ----------------------------------------------

QString MainWindow::ensureCollector(int /*discoverTimeoutMs*/) {
    // 1. Endpoint explicitement configuré : prioritaire et fiable (le Pi est
    //    joignable par nom d'hôte même si son IP change).
    if (!config_.collectorUrl.empty())
        return QString::fromStdString(config_.collectorUrl);
    // 2. Adresse captée par l'écouteur PERMANENT (voir le constructeur).
    //    On ne relance jamais de découverte ponctuelle : rebinder le port 45454
    //    casserait cet écouteur unique. Vide tant qu'aucune annonce n'a été reçue.
    return collectorUrl_;
}

// Vrai si un morfAnalytics repond a `base` (sonde breve : /healthz, 1,2 s au plus).
static bool analyticsAnswers(const QString& base) {
    QNetworkAccessManager nam;
    QNetworkReply* reply = nam.get(QNetworkRequest(QUrl(base + QStringLiteral("/healthz"))));
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timeout.start(1200);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    const bool ok = reply->isFinished() && reply->error() == QNetworkReply::NoError
                    && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
    if (!reply->isFinished()) reply->abort();
    reply->deleteLater();
    return ok;
}

QString MainWindow::ensureAnalytics() {
    const QString pinned = QString::fromStdString(config_.analyticsUrl);
    if (!pinned.isEmpty()) {
        // Adresse epinglee : on la garde si elle repond. Une IP epinglee peut devenir morte
        // (DHCP, ancien Pi) alors qu'un morfAnalytics vivant est connu par le beacon : on
        // se rabat dessus plutot que d'ouvrir une page injoignable.
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        const bool fresh = analyticsCheckedFor_ == pinned && now - analyticsCheckedAt_ < 60;
        if (!fresh && !analyticsProbing_) {
            // Sonde hors de l'interface : en attendant, la derniere adresse retenue sert.
            analyticsProbing_ = true;
            const QStringList seen = analyticsSeen_.keys();
            auto found = std::make_shared<QString>();
            runInBackground([found, pinned, seen] {
                if (analyticsAnswers(pinned)) { *found = pinned; return; }
                for (const QString& url : seen)
                    if (url != pinned && analyticsAnswers(url)) { *found = url; return; }
            }, [this, found, pinned] {
                analyticsProbing_ = false;
                const QString before = analyticsCheckedFor_ == pinned ? analyticsLive_ : pinned;
                analyticsLive_ = found->isEmpty() ? pinned : *found;
                analyticsCheckedFor_ = pinned;
                // Rien ne repond : recontroler bientot (15 s) au lieu de figer l'echec une minute.
                const qint64 checked = QDateTime::currentSecsSinceEpoch();
                analyticsCheckedAt_ = found->isEmpty() ? checked - 45 : checked;
                if (!found->isEmpty() && *found != pinned)
                    statusBar()->showMessage(QString("L'adresse morfAnalytics épinglée (%1) ne répond pas : "
                        "utilisation de %2. Mettre à jour l'adresse épinglée dans la configuration.")
                        .arg(pinned, *found), 15000);
                if (analyticsLive_ != before) {
                    applyGithubServices();
                    flushPendingReports();
                }
            });
        }
        return analyticsCheckedFor_ == pinned ? analyticsLive_ : pinned;
    }
    const QString col = !config_.collectorUrl.empty()
        ? QString::fromStdString(config_.collectorUrl) : collectorUrl_;
    const QString colHost = QUrl(col).host();
    if (!colHost.isEmpty()) {
        for (auto it = analyticsSeen_.constBegin(); it != analyticsSeen_.constEnd(); ++it) {
            if (QUrl(it.key()).host().compare(colHost, Qt::CaseInsensitive) == 0)
                return it.key();
        }
        return {};
    }
    return analyticsUrl_;
}

void MainWindow::applyGithubServices() {
    if (!githubPage_)
        return;
    githubPage_->setConfig(config_);
    githubPage_->setCollectorUrl(ensureCollector(0));
    githubPage_->setAnalyticsUrl(ensureAnalytics());
    githubPage_->setDiscoveredPeers(collectorSeen_, analyticsSeen_);
}

void MainWindow::pinCollectorUrl(const QString& url) {
    config_.collectorUrl = url.toStdString();
    std::string err;
    Config::save(configFilePath().toStdString(), config_, err);
    applyGithubServices();
    if (githubPage_)
        githubPage_->setNotice(url.isEmpty()
            ? QStringLiteral("Collecteur : automatique (1er détecté).")
            : QStringLiteral("Collecteur épinglé : %1").arg(url));
}

void MainWindow::pinAnalyticsUrl(const QString& url) {
    config_.analyticsUrl = url.toStdString();
    std::string err;
    Config::save(configFilePath().toStdString(), config_, err);
    applyGithubServices();
    if (githubPage_)
        githubPage_->setNotice(url.isEmpty()
            ? QStringLiteral("Analyses : automatique (même hôte que le collecteur).")
            : QStringLiteral("Analyses épinglées : %1").arg(url));
}

void MainWindow::pushGithubConfig() {
    const QStringList all = knownCollectorUrls();
    const QString readUrl = ensureCollector(3000);
    if (all.isEmpty()) {
        showBanner(BannerLevel::Warning,
            "Aucun morfCollector pour envoyer la configuration.");
        if (githubPage_)
            githubPage_->setNotice(QStringLiteral(
                "Aucun collecteur : envoi impossible. Choisissez-en un dans la liste."));
        return;
    }
    pushConfigToCollectors(all, readUrl, [this, all, readUrl](const collectorsync::SyncResult& r) {
    if (!r.ok) {
        showBanner(BannerLevel::Error, "Envoi refusé : " + r.error.toHtmlEscaped());
        if (githubPage_)
            githubPage_->setNotice(QStringLiteral("Envoi de config refusé : ") + r.error);
        return;
    }
    int ghFollowed = 0;
    if (config_.github.enabled) {
        for (const GitHubRepoConfig& repo : config_.github.repositories) {
            if (repo.enabled)
                ++ghFollowed;
        }
    }
    showBanner(BannerLevel::Success,
        QString("<b>Configuration envoyée</b> (%1 collecteur(s), révision %2, "
                "%3 site(s), %4 dépôt(s) GitHub). Lecture : %5")
            .arg(all.size()).arg(r.revision).arg(config_.sites.size()).arg(ghFollowed)
            .arg(readUrl.toHtmlEscaped()));
    if (githubPage_)
        githubPage_->setNotice(
            QStringLiteral("Configuration envoyée au collecteur lu : %1 (révision %2).")
                .arg(readUrl).arg(r.revision));
    });
}

void MainWindow::pushConfigToCollectors(const QStringList& all, const QString& readUrl,
                                        std::function<void(const collectorsync::SyncResult&)> done) {
    if (syncBusy_) {
        showBanner(BannerLevel::Info, "Une synchronisation est en cours : réessayez dans un instant.");
        return;
    }
    syncBusy_ = true;
    beginBusy("Envoi de la configuration à morfCollector…");
    auto result = std::make_shared<collectorsync::SyncResult>();
    runInBackground([result, all, readUrl, cfg = config_, path = configFilePath()] {
        bool haveRead = false;
        for (const QString& u : all) {
            const collectorsync::SyncResult one =
                collectorsync::synchronize(u, cfg, path, /*forceCredentials=*/true);
            if (u == readUrl || !haveRead) { *result = one; haveRead = true; }
        }
    }, [this, result, done = std::move(done)] {
        endBusy();
        syncBusy_ = false;
        done(*result);
        if (startupRerun_) {
            startupRerun_ = false;
            startupCollectorSync();
        }
    });
}

// Tous les collecteurs à qui pousser le manifeste (redondance d'archive : « les
// deux collectent »). = ceux vus par l'écouteur + l'éventuel épinglé manuel de la
// config. La LECTURE (fillCache) ne vise, elle, que ensureCollector().
QStringList MainWindow::knownCollectorUrls() const {
    QStringList urls = collectorSeen_.keys();
    const QString pinned = QString::fromStdString(config_.collectorUrl);
    if (!pinned.isEmpty() && !urls.contains(pinned))
        urls.prepend(pinned);
    return urls;
}

// ---- Travail en arriere-plan -------------------------------------------------------------
// Tout calcul long (lecture des .gz, reseau, ecriture de fichiers) quitte le fil de l'interface :
// la fenetre continue de se redessiner et l'utilisateur voit un indicateur d'activite plutot
// qu'une application qui semble figee. Les bases SQLite restent dans le fil de l'interface
// (une connexion Qt ne se partage pas entre fils) : le fil de travail ne fait que CALCULER.

void MainWindow::runInBackground(std::function<void()> work, std::function<void()> done) {
    QThreadPool::globalInstance()->start(QRunnable::create(
        [this, work = std::move(work), done = std::move(done)]() mutable {
            work();
            // Retour dans le fil de l'interface. Si la fenetre a ete detruite entre-temps,
            // l'evenement est abandonne par Qt.
            QMetaObject::invokeMethod(this, [done = std::move(done)]() mutable { if (done) done(); },
                                      Qt::QueuedConnection);
        }));
}

void MainWindow::postStatus(const QString& text) {
    QMetaObject::invokeMethod(this, [this, text] {
        if (busyCount_ > 0) { busyText_ = text; updateActivity(); }   // suit l'etape courante
        else statusBar()->showMessage(text);
    }, Qt::QueuedConnection);
}

void MainWindow::beginBusy(const QString& text) {
    if (busyCount_++ == 0)
        busySince_ = QDateTime::currentSecsSinceEpoch();
    busyText_ = text;
    if (busyCount_ == 1 && busyRow_) {
        progressBar_->setVisible(false);
        busyRow_->setVisible(true);
        busyTimer_->start();
    }
    updateActivity();
    statusBar()->clearMessage();
}

void MainWindow::showActivity(const QString& text, int percent) {
    busyText_ = text;
    if (progressBar_) {
        if (percent >= 0) progressBar_->setValue(percent);
        progressBar_->setVisible(percent >= 0);
    }
    updateActivity();
}

void MainWindow::updateActivity() {
    if (!busyLabel_ || busyCount_ <= 0)
        return;
    static const QStringList frames{QStringLiteral("◐"), QStringLiteral("◓"), QStringLiteral("◑"), QStringLiteral("◒")};
    const qint64 secs = QDateTime::currentSecsSinceEpoch() - busySince_;
    busyLabel_->setText(QStringLiteral("%1  %2  (%3 s)")
                            .arg(frames[busyFrame_ % frames.size()], busyText_).arg(secs));
}

void MainWindow::endBusy() {
    if (busyCount_ > 0) --busyCount_;
    if (busyCount_ == 0 && busyRow_) {
        busyTimer_->stop();
        busyRow_->setVisible(false);
    }
    // Plus aucun travail : le dernier message d'etape (« Rattrapage… ») ne doit pas rester colle.
    // Les callbacks de fin affichent ensuite leur propre resultat, apres cet appel.
    if (busyCount_ == 0)
        statusBar()->clearMessage();
}

// Travail commun au rattrapage d'ouverture et a « Tout synchroniser » via le collecteur :
// config poussee a chaque collecteur, puis copies recopiees depuis la source de lecture
// (et, a l'ouverture, instantanes GitHub). Tout se passe dans un fil de travail ; `done` est
// rappele dans le fil de l'interface.
void MainWindow::runCollectorWork(std::shared_ptr<CollectorWork> w, const QString& text,
                                  std::function<void()> done) {
    beginBusy(text);
    runInBackground([this, w] {
        // « Les deux collectent » : on pousse le manifeste (et les secrets) a CHAQUE collecteur
        // vu. La synchro est idempotente ; le diff ajouts/retraits n'est calcule qu'au 1er
        // passage (l'etat local est ensuite a jour) : on le capte. Source de LECTURE : le
        // collecteur epingle s'il repond, sinon le premier qui repond (une IP epinglee peut
        // etre morte alors qu'un collecteur vivant est connu par le beacon).
        bool haveRead = false;
        for (const QString& u : w->all) {
            if (cancel_) return;
            const collectorsync::SyncResult sr =
                collectorsync::synchronize(u, w->cfg, w->cfgPath, w->force);
            if (!sr.addedLabels.isEmpty())   w->added   = sr.addedLabels;
            if (!sr.removedLabels.isEmpty()) w->removed = sr.removedLabels;
            if (!haveRead || (sr.ok && (!w->r.ok || u == w->pinnedRead))) {
                w->r = sr;
                haveRead = true;
                if (sr.ok) w->readUrl = u;
            }
        }
        if (!w->r.ok)
            return;
        w->readFallback = !w->pinnedRead.isEmpty() && w->readUrl != w->pinnedRead;

        // Le reseau domine : GitHub et chaque site sont recuperes EN PARALLELE (chaque appel a son
        // propre QNetworkAccessManager et son propre cache de site, rien de partage).
        // GitHub : on LIT les instantanes (reseau) ici ; l'ecriture en base se fait dans le fil
        // de l'interface (la connexion SQLite lui appartient).
        std::future<QVector<QJsonObject>> gh;
        if (w->withGithub && w->cfg.github.enabled)
            gh = std::async(std::launch::async, [this, w] {
                return githubsync::fetchSnapshots(w->cfg, w->readUrl, &cancel_);
            });

        // Rattrapage : recopie de ce que le collecteur a recolte (comparaison des tailles).
        // Avancement commun a tous les sites, qui progressent en parallele.
        std::atomic<int> filesTotal{0}, filesDone{0};
        const auto progress = [this, &filesTotal, &filesDone](int addTotal, int addDone) {
            const int total = filesTotal += addTotal;
            const int done = filesDone += addDone;
            if (total <= 0) return;
            postStatus(QString("Rattrapage morfCollector : %1 / %2 fichier(s)").arg(done).arg(total));
            postProgress(done * 100 / total);
        };
        postStatus(QStringLiteral("Rattrapage morfCollector…"));
        std::vector<std::future<collectorsync::FillResult>> fills;
        for (const SiteConfig& s : w->cfg.sites)
            fills.push_back(std::async(std::launch::async, [this, w, &s, &progress] {
                return collectorsync::fillCache(w->readUrl, s, w->cfg.cacheRoot, &cancel_, progress);
            }));
        for (size_t i = 0; i < fills.size(); ++i) {
            const collectorsync::FillResult f = fills[i].get();
            const SiteConfig& s = w->cfg.sites[i];
            w->totalDl += f.downloaded;
            w->totalSkip += f.skipped;
            if (f.downloaded > 0)
                w->recovered << QString("%1 (%2 fichier(s))")
                                    .arg(QString::fromStdString(s.name).toHtmlEscaped()).arg(f.downloaded);
            if (!f.ok) w->problems << QString::fromStdString(s.name);
        }
        if (gh.valid() && gh.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            postStatus(QStringLiteral("Rattrapage GitHub depuis morfCollector…"));
        if (gh.valid())
            w->githubSnapshots = gh.get();
    }, [this, done = std::move(done)] {
        endBusy();
        done();
    });
}

void MainWindow::startupCollectorSync() {
    if (!configError_.isEmpty())
        return;
    if (config_.sites.empty() && !config_.github.enabled)
        return;
    const QStringList all = knownCollectorUrls();
    if (all.isEmpty())
        return;   // aucun collecteur : SiteWatch reste autonome (silencieux)
    if (syncBusy_) {   // une synchronisation est deja en cours : on rejouera a sa fin
        startupRerun_ = true;
        return;
    }
    syncBusy_ = true;

    auto w = std::make_shared<CollectorWork>();
    w->cfg = config_;
    w->cfgPath = configFilePath();
    w->all = all;
    w->pinnedRead = ensureCollector(2500);
    w->force = false;
    w->withGithub = true;

    runCollectorWork(w, QStringLiteral("Synchronisation avec morfCollector…"), [this, w] {
        syncBusy_ = false;
        if (!w->r.ok) {
            showBanner(BannerLevel::Warning,
                "morfCollector détecté mais synchronisation impossible : " + w->r.error.toHtmlEscaped());
            statusBar()->clearMessage();
        } else {
            collectorStartupDone_ = true;   // pas marque « fait » en cas d'echec : un collecteur decouvert plus tard relance
            int githubDays = 0;
            if (githubPage_) {
                applyGithubServices();
                if (w->readFallback)
                    githubPage_->setCollectorUrl(w->readUrl);   // l'epingle ne repond pas
                githubDays = githubPage_->applyCatchUp(w->githubSnapshots);
            }

            // Un seul bandeau qui dit tout ce qui s'est passe a l'ouverture.
            QStringList lines;
            if (!w->removed.isEmpty())
                lines << QString("<b>%1 site(s) retiré(s)</b> de la configuration : %2. La collecte "
                                 "s'arrête, mais les copies déjà conservées sur le Pi ne sont pas "
                                 "effacées (« Copies locales » pour les supprimer).")
                             .arg(w->removed.size()).arg(w->removed.join(", ").toHtmlEscaped());
            if (!w->added.isEmpty())
                lines << QString("<b>%1 nouveau(x) site(s)</b> confié(s) à la collecte : %2.")
                             .arg(w->added.size()).arg(w->added.join(", ").toHtmlEscaped());
            if (w->readFallback)
                lines << QString("Le collecteur épinglé (%1) ne répond pas : lecture depuis %2. "
                                 "Mettez à jour l'adresse épinglée dans la configuration.")
                             .arg(w->pinnedRead.toHtmlEscaped(), w->readUrl.toHtmlEscaped());
            if (!w->recovered.isEmpty())
                lines << "<b>Logs mis à jour depuis morfCollector</b> : " + w->recovered.join(", ") + ".";
            if (githubDays > 0)
                lines << QString("<b>GitHub mis à jour depuis morfCollector</b> : %1 jour(s) de trafic récupéré(s).")
                             .arg(githubDays);
            if (!w->problems.isEmpty())
                lines << "Rattrapage incomplet pour : " + w->problems.join(", ").toHtmlEscaped() + ".";
            if (!lines.isEmpty()) {
                const bool warn = !w->removed.isEmpty() || !w->problems.isEmpty() || w->readFallback;
                showBanner(warn ? BannerLevel::Warning : BannerLevel::Info, lines.join("<br>"));
            } else if (w->r.pushed) {
                statusBar()->showMessage(QString("morfCollector à jour (révision %1).").arg(w->r.revision), 8000);
            }
            consolidateStaleSites();   // les logs recopies sont maintenant a analyser
        }
        if (startupRerun_) {
            startupRerun_ = false;
            QTimer::singleShot(0, this, [this] { startupCollectorSync(); });
        }
    });
}

// Remplit la verite web des sites dont le cache a change depuis la derniere consolidation
// (logs recopies du collecteur, ou telecharges en SFTP lors d'une session precedente), puis
// republie vers morfAnalytics. Le calcul (lecture des .gz) est fait en arriere-plan ; seule
// l'ecriture en base et la publication reviennent dans le fil de l'interface.
void MainWindow::consolidateStaleSites() {
    if (!configError_.isEmpty() || config_.sites.empty())
        return;
    if (syncBusy_)
        return;   // le rattrapage en cours rappellera cette fonction a sa fin
    WebAuthorityStore* web = webStore();
    if (!web)
        return;

    struct Job { SiteConfig site; };
    auto jobs = std::make_shared<std::vector<Job>>();
    for (const SiteConfig& s : config_.sites) {
        const QMap<QString, qint64> sizes = siteanalysis::siteLogSizes(config_.cacheRoot, s);
        if (!sizes.isEmpty() && web->needsConsolidation(QString::fromStdString(s.id), sizes))
            jobs->push_back({s});
    }
    if (jobs->empty())
        return;
    syncBusy_ = true;

    const std::string cacheRoot = config_.cacheRoot;
    const std::string fromStr = fromDate_->date().toString("yyyy-MM-dd").toStdString();
    const std::string toStr   = toDate_->date().toString("yyyy-MM-dd").toStdString();
    auto results = std::make_shared<std::vector<siteanalysis::Result>>(jobs->size());
    beginBusy(QString("Historique web : analyse de %1 site(s)…").arg(jobs->size()));

    runInBackground([this, jobs, results, cacheRoot, fromStr, toStr] {
        for (size_t i = 0; i < jobs->size(); ++i) {
            if (cancel_) return;
            postStatus(QString("Historique web : analyse de %1 (%2/%3)…")
                           .arg(QString::fromStdString((*jobs)[i].site.name)).arg(i + 1).arg(jobs->size()));
            if (jobs->size() > 1) postProgress(static_cast<int>(i * 100 / jobs->size()));
            (*results)[i] = siteanalysis::computeSite(cacheRoot, (*jobs)[i].site, fromStr, toStr, /*wantFull=*/true);
        }
    }, [this, jobs, results] {
        endBusy();
        syncBusy_ = false;
        WebAuthorityStore* store = webStore();
        QStringList names;
        for (size_t i = 0; i < jobs->size(); ++i) {
            const siteanalysis::Result& r = (*results)[i];
            if (r.sizes.isEmpty() || !store) continue;   // analyse interrompue
            const SiteConfig& site = (*jobs)[i].site;
            store->consolidate(QString::fromStdString(site.id), r.full, r.sizes);
            postReport(siteanalysis::buildReport(site, r.stats, store));
            names << QString::fromStdString(site.name);
        }
        if (!names.isEmpty()) {
            refreshSitesOverview();
            statusBar()->showMessage(QString("Historique web consolidé pour %1 site(s) : %2.")
                                         .arg(names.size()).arg(names.join(", ")), 10000);
        } else {
            statusBar()->clearMessage();
        }
        if (startupRerun_) {
            startupRerun_ = false;
            QTimer::singleShot(0, this, [this] { startupCollectorSync(); });
        }
    });
}

// --- Onglet « Copies locales » ----------------------------------------------

namespace {
QString humanSize(qint64 b) {
    const char* u[] = {"o", "Ko", "Mo", "Go", "To"};
    double x = static_cast<double>(b);
    int i = 0;
    while (x >= 1024.0 && i < 4) { x /= 1024.0; ++i; }
    return QString::number(x, 'f', i ? 1 : 0) + " " + u[i];
}
QString whenTs(qint64 ts) {
    return ts > 0 ? QDateTime::fromSecsSinceEpoch(ts).toString("dd/MM/yyyy HH:mm")
                  : QStringLiteral("jamais");
}
QString frAdmin(const QString& s) {
    if (s == "active")   return QStringLiteral("Actif");
    if (s == "suspended")return QStringLiteral("Suspendu");
    if (s == "retired")  return QStringLiteral("Retiré");
    return s;
}
QString frOp(const QString& s) {
    if (s == "idle")        return QStringLiteral("Au repos");
    if (s == "waiting")     return QStringLiteral("En attente");
    if (s == "collecting")  return QStringLiteral("Collecte…");
    if (s == "error")       return QStringLiteral("Erreur");
    if (s == "auth_failed") return QStringLiteral("Auth. refusée");
    if (s == "unreachable") return QStringLiteral("Injoignable");
    return s.isEmpty() ? QStringLiteral("-") : s;
}
void styleTable(QTableWidget* t) {
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setAlternatingRowColors(true);
    t->setShowGrid(false);
    t->verticalHeader()->setVisible(false);
    t->horizontalHeader()->setStretchLastSection(true);
}
} // namespace

void MainWindow::buildCopiesTab() {
    copiesTab_ = new QWidget;
    auto* v = new QVBoxLayout(copiesTab_);
    v->setSpacing(10);

    auto* intro = new QLabel(
        "Archives conservées par <b>morfCollector</b> - le service qui récupère les "
        "journaux avant leur disparition chez l'hébergeur et les garde localement "
        "(sur le Raspberry Pi, par exemple). SiteWatch ne modifie jamais ces fichiers "
        "directement : toutes les actions sont exécutées par le collecteur.");
    intro->setProperty("muted", true);
    intro->setWordWrap(true);
    v->addWidget(intro);

    auto* top = new QHBoxLayout;
    copiesStatus_ = new QLabel("Cliquez sur « Rafraîchir » pour interroger le collecteur.");
    copiesStatus_->setWordWrap(true);
    top->addWidget(copiesStatus_, 1);
    auto* refreshBtn = new QPushButton("Rafraîchir");
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshCopies);
    top->addWidget(refreshBtn);
    v->addLayout(top);

    auto* tables = new QHBoxLayout;
    copiesSourcesTable_ = new QTableWidget;
    copiesSourcesTable_->setColumnCount(6);
    copiesSourcesTable_->setHorizontalHeaderLabels(
        {"Site", "État", "Opérationnel", "Objets", "Taille", "Dernière collecte"});
    styleTable(copiesSourcesTable_);
    connect(copiesSourcesTable_, &QTableWidget::itemSelectionChanged,
            this, &MainWindow::loadCopiesObjects);
    tables->addWidget(copiesSourcesTable_, 3);

    copiesObjectsTable_ = new QTableWidget;
    copiesObjectsTable_->setColumnCount(3);
    copiesObjectsTable_->setHorizontalHeaderLabels({"Fichier", "Période", "Taille"});
    styleTable(copiesObjectsTable_);
    tables->addWidget(copiesObjectsTable_, 2);
    v->addLayout(tables, 1);

    // Sélections courantes (source / objet).
    auto srcId = [this]() -> QString {
        const int r = copiesSourcesTable_->currentRow();
        auto* it = (r >= 0) ? copiesSourcesTable_->item(r, 0) : nullptr;
        return it ? it->data(Qt::UserRole).toString() : QString();
    };
    auto srcLabel = [this]() -> QString {
        const int r = copiesSourcesTable_->currentRow();
        auto* it = (r >= 0) ? copiesSourcesTable_->item(r, 0) : nullptr;
        return it ? it->text() : QString();
    };
    auto objId = [this]() -> QString {
        const int r = copiesObjectsTable_->currentRow();
        auto* it = (r >= 0) ? copiesObjectsTable_->item(r, 0) : nullptr;
        return it ? it->data(Qt::UserRole).toString() : QString();
    };
    auto objName = [this]() -> QString {
        const int r = copiesObjectsTable_->currentRow();
        auto* it = (r >= 0) ? copiesObjectsTable_->item(r, 0) : nullptr;
        return it ? it->text() : QString();
    };
    auto needSource = [this, srcId]() -> QString {
        const QString id = srcId();
        if (id.isEmpty() || collectorUrl_.isEmpty())
            showBanner(BannerLevel::Info, "Sélectionnez d'abord un site dans la liste.");
        return id;
    };

    auto* actions = new QHBoxLayout;
    auto* collectBtn = new QPushButton("Collecter maintenant");
    connect(collectBtn, &QPushButton::clicked, this, [this, needSource]{
        const QString id = needSource(); if (id.isEmpty()) return;
        runInBackground([url = collectorUrl_, id] { CollectorClient::collectNow(url, id); }, {});
        statusBar()->showMessage("Collecte demandée au collecteur…");
        QTimer::singleShot(1500, this, [this]{ refreshCopies(); });
    });
    auto* suspendBtn = new QPushButton("Suspendre");
    connect(suspendBtn, &QPushButton::clicked, this, [this, needSource]{
        const QString id = needSource(); if (id.isEmpty()) return;
        runInBackground([url = collectorUrl_, id] { CollectorClient::suspend(url, id); }, [this] { refreshCopies(); });
    });
    auto* resumeBtn = new QPushButton("Reprendre");
    connect(resumeBtn, &QPushButton::clicked, this, [this, needSource]{
        const QString id = needSource(); if (id.isEmpty()) return;
        runInBackground([url = collectorUrl_, id] { CollectorClient::resume(url, id); }, [this] { refreshCopies(); });
    });
    actions->addWidget(collectBtn);
    actions->addWidget(suspendBtn);
    actions->addWidget(resumeBtn);
    actions->addStretch();

    auto* exportBtn = new QPushButton("Exporter le fichier…");
    connect(exportBtn, &QPushButton::clicked, this, [this, objId, objName]{
        const QString oid = objId();
        if (oid.isEmpty() || collectorUrl_.isEmpty()) {
            showBanner(BannerLevel::Info, "Sélectionnez d'abord un fichier."); return;
        }
        const QString path = QFileDialog::getSaveFileName(this, "Exporter l'archive", objName());
        if (path.isEmpty()) return;
        bool ok = false; QString err;
        const QByteArray bytes = CollectorClient::download(collectorUrl_, oid, ok, err);
        if (!ok) { showBanner(BannerLevel::Error, "Export impossible : " + err.toHtmlEscaped()); return; }
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly)) { showBanner(BannerLevel::Error, "Écriture impossible."); return; }
        f.write(bytes);
        showBanner(BannerLevel::Success, "Archive exportée : " + path.toHtmlEscaped());
    });
    auto* delObjBtn = new QPushButton("Supprimer le fichier…");
    connect(delObjBtn, &QPushButton::clicked, this, [this, objId, objName]{
        const QString oid = objId();
        if (oid.isEmpty() || collectorUrl_.isEmpty()) {
            showBanner(BannerLevel::Info, "Sélectionnez d'abord un fichier."); return;
        }
        if (QMessageBox::question(this, "Supprimer le fichier",
                "Supprimer définitivement « " + objName() + " » du collecteur ?\n"
                "Cette action est irréversible.") != QMessageBox::Yes) return;
        CollectorClient::deleteObject(collectorUrl_, oid);
        loadCopiesObjects();
        refreshCopies();
    });
    actions->addWidget(exportBtn);
    actions->addWidget(delObjBtn);
    actions->addSpacing(16);

    auto* delSiteBtn = new QPushButton("Supprimer les copies du site…");
    connect(delSiteBtn, &QPushButton::clicked, this, [this, needSource, srcLabel]{
        const QString id = needSource(); if (id.isEmpty()) return;
        if (QMessageBox::question(this, "Supprimer les copies du site",
                "Supprimer définitivement TOUTES les copies conservées pour « "
                + srcLabel() + " » ?\nCette action est irréversible.") != QMessageBox::Yes) return;
        CollectorClient::deleteSourceObjects(collectorUrl_, id);
        loadCopiesObjects();
        refreshCopies();
    });
    auto* delSrcBtn = new QPushButton("Supprimer le site retiré…");
    connect(delSrcBtn, &QPushButton::clicked, this, [this, needSource, srcLabel]{
        const QString id = needSource(); if (id.isEmpty()) return;
        if (QMessageBox::question(this, "Supprimer le site",
                "Supprimer définitivement le site « " + srcLabel()
                + " » et tout son historique du collecteur ?") != QMessageBox::Yes) return;
        const CollectorClient::Reply r = CollectorClient::deleteSource(collectorUrl_, id);
        if (r.status == 409)
            showBanner(BannerLevel::Warning,
                "Ce site est encore actif. Il faut d'abord le retirer de la "
                "configuration (il passera « retiré ») avant de pouvoir le supprimer.");
        refreshCopies();
    });
    actions->addWidget(delSiteBtn);
    actions->addWidget(delSrcBtn);
    v->addLayout(actions);

    tabs_->addTab(copiesTab_, "Copies locales");
}

void MainWindow::refreshCopies() {
    const QString url = ensureCollector(3000);
    if (url.isEmpty()) {
        copiesStatus_->setText(
            "Aucun morfCollector détecté sur le réseau. Les copies locales ne sont "
            "disponibles que lorsque le service tourne (sur le Raspberry Pi, par ex.). "
            "SiteWatch fonctionne sans lui, en téléchargement direct.");
        copiesSourcesTable_->setRowCount(0);
        copiesObjectsTable_->setRowCount(0);
        return;
    }

    copiesStatus_->setText("Interrogation du collecteur…");
    auto st_ = std::make_shared<CollectorClient::Reply>();
    auto s_ = std::make_shared<CollectorClient::Reply>();
    runInBackground([url, st_, s_] {
        *st_ = CollectorClient::getStatus(url);
        *s_ = CollectorClient::getSources(url);
    }, [this, st_, s_] {
    const CollectorClient::Reply& st = *st_;
    const QJsonObject m = st.json.value("metrics").toObject();
    copiesStatus_->setText(QString(
        "Collecteur <b>%1</b> - %2 objet(s), %3 conservés, dernière collecte %4, %5 erreur(s).")
        .arg(st.json.value("host").toString().toHtmlEscaped())
        .arg(m.value("objects").toInt())
        .arg(humanSize(static_cast<qint64>(m.value("bytes").toDouble())))
        .arg(whenTs(static_cast<qint64>(m.value("last_collect_ts").toDouble())))
        .arg(m.value("errors").toInt(0)));

    const CollectorClient::Reply& s = *s_;
    const QJsonArray arr = s.json.value("sources").toArray();
    copiesSourcesTable_->setRowCount(arr.size());
    int r = 0;
    for (const QJsonValue& val : arr) {
        const QJsonObject o = val.toObject();
        auto* site = new QTableWidgetItem(o.value("label").toString());
        site->setData(Qt::UserRole, o.value("source_id").toString());
        copiesSourcesTable_->setItem(r, 0, site);
        copiesSourcesTable_->setItem(r, 1, new QTableWidgetItem(frAdmin(o.value("admin_state").toString())));
        copiesSourcesTable_->setItem(r, 2, new QTableWidgetItem(frOp(o.value("operational_state").toString())));
        copiesSourcesTable_->setItem(r, 3, new QTableWidgetItem(QString::number(o.value("objects").toInt())));
        copiesSourcesTable_->setItem(r, 4, new QTableWidgetItem(humanSize(static_cast<qint64>(o.value("bytes").toDouble()))));
        copiesSourcesTable_->setItem(r, 5, new QTableWidgetItem(whenTs(static_cast<qint64>(o.value("last_collect_ts").toDouble()))));
        ++r;
    }
    copiesObjectsTable_->setRowCount(0);
    });
}

void MainWindow::loadCopiesObjects() {
    copiesObjectsTable_->setRowCount(0);
    const int r = copiesSourcesTable_->currentRow();
    if (r < 0 || collectorUrl_.isEmpty())
        return;
    auto* it = copiesSourcesTable_->item(r, 0);
    if (!it) return;
    const QString id = it->data(Qt::UserRole).toString();

    auto reply = std::make_shared<CollectorClient::Reply>();
    runInBackground([url = collectorUrl_, id, reply] { *reply = CollectorClient::getObjects(url, id); },
                    [this, id, reply] {
    const int cur = copiesSourcesTable_->currentRow();
    auto* sel = cur >= 0 ? copiesSourcesTable_->item(cur, 0) : nullptr;
    if (!sel || sel->data(Qt::UserRole).toString() != id)
        return;   // la selection a change pendant la lecture
    const CollectorClient::Reply& o = *reply;
    copiesObjectsTable_->setRowCount(0);
    const QJsonArray arr = o.json.value("objects").toArray();
    copiesObjectsTable_->setRowCount(arr.size());
    int row = 0;
    for (const QJsonValue& val : arr) {
        const QJsonObject j = val.toObject();
        auto* name = new QTableWidgetItem(j.value("original_name").toString());
        name->setData(Qt::UserRole, j.value("object_id").toString());
        copiesObjectsTable_->setItem(row, 0, name);
        copiesObjectsTable_->setItem(row, 1, new QTableWidgetItem(j.value("period").toString()));
        copiesObjectsTable_->setItem(row, 2, new QTableWidgetItem(humanSize(static_cast<qint64>(j.value("size").toDouble()))));
        ++row;
    }
    });
}

void MainWindow::onAnalyze() {
    if (!configError_.isEmpty() || config_.sites.empty()) {
        QMessageBox::warning(this, "SiteWatch",
            "Aucune configuration valide.\n\nCopiez config.example.json en "
            "config.json et renseignez vos sites.");
        return;
    }

    const std::string siteName = siteSelector_->currentText().toStdString();
    const std::string fromStr = fromDate_->date().toString("yyyy-MM-dd").toStdString();
    const std::string toStr   = toDate_->date().toString("yyyy-MM-dd").toStdString();

    CacheManager cache(config_.cacheRoot);
    std::vector<std::string> logs = cache.localLogs(siteName);

    // Ne garder que les fichiers de ce site (même filtre que le téléchargement).
    if (const SiteConfig* site = currentSite(); site && !site->name.empty()) {
        logs.erase(std::remove_if(logs.begin(), logs.end(),
            [&](const std::string& path) {
                return !fileBelongsToSite(fs::path(path).filename().string(),
                                          site->name, site->logMatch);
            }), logs.end());
    }

    if (logs.empty()) {
        statusBar()->showMessage(
            QString("Aucun fichier .gz dans %1/%2 (téléchargement SFTP en Phase 2).")
                .arg(QString::fromStdString(config_.cacheRoot),
                     QString::fromStdString(siteName)));
        return;
    }

    // --- Pipeline coeur : lecture -> parsing -> filtre de date -> stats ---
    // Module partage avec l'outil headless : une seule lecture des logs alimente la
    // periode affichee ET, si un fichier a change, la verite web (tout l'historique).
    const SiteConfig* analysed = currentSite();
    if (!analysed)
        return;
    WebAuthorityStore* web = webStore();
    const QString siteId = QString::fromStdString(analysed->id);
    const QMap<QString, qint64> sizes = siteanalysis::siteLogSizes(config_.cacheRoot, *analysed);
    const bool consolidate = web && !siteId.isEmpty() && !sizes.isEmpty() && web->needsConsolidation(siteId, sizes);
    // Lecture et analyse des .gz en arriere-plan : les boutons restent utilisables.
    const int gen = ++analyzeGen_;
    const SiteConfig siteCopy = *analysed;
    const std::string cacheRoot = config_.cacheRoot;
    const QString period = QString("%1 → %2").arg(fromDate_->date().toString("dd/MM/yyyy"),
                                                  toDate_->date().toString("dd/MM/yyyy"));
    const int files = static_cast<int>(logs.size());
    auto res = std::make_shared<siteanalysis::Result>();
    beginBusy(QString("Analyse de %1…").arg(QString::fromStdString(siteName)));
    runInBackground([res, cacheRoot, siteCopy, fromStr, toStr, consolidate] {
        *res = siteanalysis::computeSite(cacheRoot, siteCopy, fromStr, toStr, consolidate, /*keepEntries=*/true);
    }, [this, res, gen, siteCopy, siteId, consolidate, period, files] {
        endBusy();
        WebAuthorityStore* store = webStore();
        if (consolidate && store)
            store->consolidate(siteId, res->full, res->sizes);
        postReport(siteanalysis::buildReport(siteCopy, res->stats, store));
        refreshSitesOverview();
        if (gen != analyzeGen_)
            return;   // une analyse plus recente a ete demandee : son affichage prime
        entries_ = std::move(res->entries);
        const unsigned long long totalBytes = res->totalBytes;
        lastStats_ = std::move(res->stats);
        displayStats(lastStats_);

        // Ligne d'en-tete permanente.
        metaHeader_->setText(QString("Site : %1      Période : %2      %3 fichier(s) - %4")
            .arg(QString::fromStdString(siteCopy.name), period)
            .arg(files)
            .arg(humanSize(totalBytes)));

            statusBar()->showMessage("Analyse terminée.");
        statusRight_->setText("Dernière analyse : " +
            QDateTime::currentDateTime().toString("dd/MM/yyyy HH:mm:ss") + "  ✓");
    });
}

WebAuthorityStore* MainWindow::webStore() {
    if (!webStore_) {
        const QString path = QDir::cleanPath(QString::fromStdString(config_.cacheRoot)
                                             + QStringLiteral("/web/web.sqlite"));
        auto store = std::make_unique<WebAuthorityStore>(path);
        if (!store->open())
            return nullptr;   // pas de magasin : SiteWatch retombe sur l'analyse en memoire
        webStore_ = std::move(store);
    }
    return webStore_.get();
}

void MainWindow::publishAnalytics() {
    const SiteConfig* site = currentSite();
    if (!site) return;
    postReport(siteanalysis::buildReport(*site, lastStats_, webStore()));
}

// POST asynchrone de la synthese d'un site vers morfAnalytics (sans attente).
//
// Une synthese qui n'a pas pu partir (morfAnalytics pas encore vu sur le reseau, injoignable)
// n'est pas perdue : la derniere par site est gardee et renvoyee des qu'il est joignable.
void MainWindow::postReport(const QJsonObject& body) {
    const QString siteId = body.value(QStringLiteral("site_id")).toString();
    const QString analytics = ensureAnalytics();
    if (analytics.isEmpty()) {
        pendingReports_.insert(siteId, body);
        return;
    }
    auto* nam = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(analytics + "/sitewatch/ingest"));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto* reply = nam->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, [this, reply, nam, body, siteId] {
        const bool ok = reply->error() == QNetworkReply::NoError
                        && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
        if (ok) {
            pendingReports_.remove(siteId);
            if (!pendingReports_.isEmpty())
                flushPendingReports();   // morfAnalytics repond : on rattrape les autres sites
        } else {
            pendingReports_.insert(siteId, body);
            statusBar()->showMessage("Publication morfAnalytics échouée (renvoi dès qu'il est joignable) : "
                                     + reply->errorString(), 8000);
        }
        reply->deleteLater(); nam->deleteLater();
    });
}

void MainWindow::flushPendingReports() {
    const QMap<QString, QJsonObject> pending = pendingReports_;
    pendingReports_.clear();   // un echec les remet en attente, sans boucle
    for (const QJsonObject& report : pending)
        postReport(report);
}

void MainWindow::displayStats(const Stats& s) {
    const long t = s.totalRequests;
    kTotal_.value->setText(num(t));
    kHumans_.value->setText(num(s.humans));
    kHumans_.sub->setText(pct(s.humans, t));
    kRobots_.value->setText(num(s.bots));
    kRobots_.sub->setText(pct(s.bots, t));
    k404_.value->setText(num(s.errors404));
    k404_.sub->setText(pct(s.errors404, t));
    k403_.value->setText(num(s.errors403));
    k403_.sub->setText(pct(s.errors403, t));
    k500_.value->setText(num(s.errors500));
    k500_.sub->setText(pct(s.errors500, t));

    fillHealth(s);
    fillRobotsTree(s);
    fillTopRobots(s);
    rebuildDonut(s);

    {
        auto rows = sortedByValue(s.attackActivity);
        rows.emplace_back("Erreurs 404", s.errors404);
        rows.emplace_back("Erreurs 403", s.errors403);
        rows.emplace_back("Erreurs 500", s.errors500);
        // Conserve le libellé brut (sans pastille) pour retrouver les entrées
        // de la catégorie au double-clic / à l'export.
        std::vector<QString> raw;
        raw.reserve(rows.size());
        for (auto& r : rows) raw.push_back(r.first);
        setRows(securityTable_, rows);
        for (int i = 0; i < static_cast<int>(raw.size()); ++i)
            if (auto* it = securityTable_->item(i, 0)) {
                it->setData(Qt::UserRole, raw[i]);
                it->setIcon(icons::icon(icons::Glyph::Dot, stateColor(isSevereLabel(raw[i]) ? 2 : 1)));
            }
    }
    setRows3(activityTable_, sortedByValue(s.normalActivity), t);
    setRows(pagesTable_,    sortedByValue(s.topPages, 50));
    {
        const auto rows = sortedByValue(s.referers);
        setRows(referersTable_, rows);
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const std::string label = rows[i].first.toStdString();
            const auto a = s.referersAssets.find(label);
            const long assets = a == s.referersAssets.end() ? 0 : a->second;
            QString assetText = assets ? num(assets) : QString();
            const auto ak = s.referersAssetKinds.find(label);
            if (assets && ak != s.referersAssetKinds.end() && !ak->second.empty()) {
                const auto top = std::max_element(ak->second.begin(), ak->second.end(),
                    [](const auto& x, const auto& y) { return x.second < y.second; });
                static const QMap<QString, QString> kindNames{
                    {"image", "images"}, {"style_script", "styles/scripts"}, {"font", "polices"},
                    {"icon", "icônes"}, {"media", "médias"}, {"other", "autres"}};
                assetText += " (" + kindNames.value(QString::fromStdString(top->first), "autres") + ")";
            }
            auto* av = new QTableWidgetItem(assetText);
            av->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            referersTable_->setItem(i, 2, av);
            const std::string kind = StatsEngine::refererKind(label);
            QString name = QStringLiteral("Autre site");
            if (kind == "direct") name = QStringLiteral("Direct");
            else if (kind == "search") name = QStringLiteral("Moteur de recherche");
            else if (kind == "social") name = QStringLiteral("Réseau social");
            else if (kind == "mail") name = QStringLiteral("Messagerie / webmail");
            // Un référent qui n'a servi que des ressources n'est pas une visite.
            if (assets > 0 && assets == rows[i].second) name += QStringLiteral(" (ressources seules)");
            const std::string conf = StatsEngine::mailConfidence(s, label);
            if (conf == "high") name += QStringLiteral(" · indice fort de mail");
            else if (conf == "medium") name += QStringLiteral(" · indice de mail");
            referersTable_->setItem(i, 3, new QTableWidgetItem(name));
        }
    }
    fillUrls();

    rebuildChart();
}

namespace {
// Une ligne du tableau de synthese des sites (calculee en arriere-plan).
struct OverviewRow {
    QString name;
    Stats stats;
    int level = 0;
    QDateTime lastSync;
};
} // namespace

// Le tableau est calcule en arriere-plan (lecture des .gz de TOUS les sites sur la periode) puis
// presente dans le fil de l'interface. Un compteur de generation ecarte un resultat devenu
// perime si une nouvelle demande est arrivee entre-temps.
void MainWindow::refreshSitesOverview() {
    if (!sitesTable_ || !sitesSummary_) return;

    if (configError_.size() > 0 || config_.sites.empty()) {
        sitesTable_->setSortingEnabled(false);
        sitesTable_->setRowCount(0);
        sitesSummary_->setText("Aucun site configuré.");
        return;
    }

    const int gen = ++overviewGen_;
    sitesSummary_->setText("Calcul de la synthèse des sites…");
    const std::string fromStr = fromDate_->date().toString("yyyy-MM-dd").toStdString();
    const std::string toStr = toDate_->date().toString("yyyy-MM-dd").toStdString();
    const Config cfg = config_;   // copie : le fil de travail ne lit jamais config_
    auto result = std::make_shared<std::vector<OverviewRow>>();
    result->reserve(cfg.sites.size());

    runInBackground([this, cfg, fromStr, toStr, result] {
        CacheManager cache(cfg.cacheRoot);
        for (const auto& site : cfg.sites) {
            if (cancel_) return;
            OverviewRow row;
            row.name = QString::fromStdString(site.name);
            row.stats = analyzeSiteStats(cfg.cacheRoot, site, fromStr, toStr);
            row.level = healthLevel(row.stats);
            for (const std::string& file : cache.localLogs(site.name)) {
                if (!fileBelongsToSite(fs::path(file).filename().string(), site.name, site.logMatch))
                    continue;
                const QDateTime modified = QFileInfo(QString::fromStdString(file)).lastModified();
                if (modified.isValid() && (!row.lastSync.isValid() || modified > row.lastSync))
                    row.lastSync = modified;
            }
            result->push_back(std::move(row));
        }
    }, [this, gen, result] {
        if (gen != overviewGen_ || !sitesTable_ || !sitesSummary_)
            return;   // une demande plus recente est en cours
        std::vector<OverviewRow>& rows = *result;
        sitesTable_->setSortingEnabled(false);
        sitesTable_->setRowCount(0);

        std::sort(rows.begin(), rows.end(), [](const OverviewRow& a, const OverviewRow& b) {
            if (a.level != b.level) return a.level > b.level;
            return a.name.toLower() < b.name.toLower();
        });

        sitesTable_->setRowCount(static_cast<int>(rows.size()));
        int r = 0;
        for (const OverviewRow& row : rows) {
            const Stats& s = row.stats;
            const long attacks = sumAttacks(s);
            const long ai = aiBots(s);
            const long google = botOf(s, "Google");
            const long wp = normalActivityTotal(s);

            auto* name = textItem(row.name, row.name.toLower());
            name->setData(Qt::UserRole + 1, row.name);
            sitesTable_->setItem(r, 0, name);
            auto* stateItem = textItem(healthLabel(row.level), row.level);
            stateItem->setIcon(icons::icon(icons::Glyph::Dot, stateColor(row.level)));
            sitesTable_->setItem(r, 1, stateItem);
            sitesTable_->setItem(r, 2, numberItem(s.humans));
            sitesTable_->setItem(r, 3, numberItem(s.bots));
            sitesTable_->setItem(r, 4, numberItem(ai));
            sitesTable_->setItem(r, 5, numberItem(google));
            sitesTable_->setItem(r, 6, numberItem(s.errors404));
            sitesTable_->setItem(r, 7, numberItem(s.errors500));
            sitesTable_->setItem(r, 8, numberItem(attacks));
            sitesTable_->setItem(r, 9, numberItem(wp));
            sitesTable_->setItem(r, 10, textItem(
                row.lastSync.isValid() ? row.lastSync.toString("dd/MM/yyyy HH:mm") : "Jamais",
                row.lastSync.isValid() ? row.lastSync.toSecsSinceEpoch() : 0));
            sitesTable_->setItem(r, 11, textItem(attentionSummary(s)));
            sitesTable_->setItem(r, 12, textItem(recommendedAction(s)));
            ++r;
        }
        sitesTable_->setSortingEnabled(true);

        auto maxBy = [&](auto getter) -> QString {
            const OverviewRow* best = nullptr;
            long bestValue = -1;
            for (const OverviewRow& row : rows) {
                const long value = getter(row.stats);
                if (value > bestValue) { bestValue = value; best = &row; }
            }
            return best && bestValue > 0 ? QString("%1 (%2)").arg(best->name, num(bestValue)) : "Aucun";
        };
        const auto bestHealth = std::min_element(rows.begin(), rows.end(), [](const OverviewRow& a, const OverviewRow& b) {
            if (a.level != b.level) return a.level < b.level;
            return a.name.toLower() < b.name.toLower();
        });

        Theme& th = Theme::instance();
        const int ip = 13;
        auto item = [&](icons::Glyph g, const QString& colorTok, const QString& label,
                        const QString& value) {
            return icons::span(g, th.color(colorTok), ip) + " " + label + " : " + value;
        };
        sitesSummary_->setText(QStringList{
            item(icons::Glyph::Trophy,  "accent",    "Site le plus visité",
                 maxBy([](const Stats& s) { return s.humans; })),
            item(icons::Glyph::Shield,  "danger",    "Site le plus attaqué",
                 maxBy([](const Stats& s) { return sumAttacks(s); })),
            item(icons::Glyph::Robot,   "textMuted", "Robots IA",
                 maxBy([](const Stats& s) { return aiBots(s); })),
            item(icons::Glyph::CrossCircle, "kpi404", "Erreurs 404",
                 maxBy([](const Stats& s) { return s.errors404; })),
            item(icons::Glyph::TrendUp, "accent",    "Activité Google",
                 maxBy([](const Stats& s) { return botOf(s, "Google"); })),
            item(icons::Glyph::Heart,   "ok",        "Meilleur état",
                 bestHealth != rows.end() ? bestHealth->name : QString("Aucun")),
        }.join("   ·   "));
    });
}

void MainWindow::fillUrls() {
    const int mode = urlFilter_ ? urlFilter_->currentIndex() : 0;
    std::map<std::string, long> agg;
    for (const auto& e : entries_) {
        bool keep = false;
        switch (mode) {
            case 0: keep = true;                        break;  // Toutes les URL
            case 1: keep = isProbableAttack(e.url);     break;  // Attaques probables
            case 2: keep = isWordPressInternal(e.url);  break;  // Fonctionnement WordPress
            case 3: keep = (e.status == 404);           break;  // Erreurs 404
            case 4: keep = isSystemRequest(e.url);      break;  // Requêtes système
        }
        if (keep) ++agg[e.url];
    }
    std::vector<std::pair<QString, long>> rows;
    rows.reserve(agg.size());
    for (const auto& [url, n] : agg)
        rows.emplace_back(QString::fromStdString(url), n);
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    if (rows.size() > 100) rows.resize(100);
    setRows(attackedTable_, rows);
}

void MainWindow::showUrlDetail(const QString& url) {
    openDetail(DetailSource::Url, url);
}

std::vector<const LogEntry*> MainWindow::matchesFor(DetailSource src, const QString& label) const {
    std::vector<const LogEntry*> out;
    const std::string lab = label.toStdString();
    // Onglet Sécurité : les lignes "Erreurs 404/403/500" filtrent par code HTTP.
    const bool byError = (src == DetailSource::Attack) && label.startsWith("Erreurs ");
    const int errCode = byError ? label.mid(QStringLiteral("Erreurs ").size()).toInt() : 0;

    for (const auto& e : entries_) {
        bool keep = false;
        switch (src) {
            case DetailSource::Url:
                keep = (e.url == lab);
                break;
            case DetailSource::Referer:
                // Les référents ne sont comptés que pour les humains (cf. StatsEngine).
                keep = !BotDetector::detect(e.userAgent).isBot
                       && StatsEngine::classifyReferer(e.referer) == lab;
                break;
            case DetailSource::Attack:
                if (byError) {
                    keep = (e.status == errCode);
                } else {
                    const auto a = StatsEngine::classifyActivity(e);
                    keep = (a.type == StatsEngine::ActivityType::Attack && a.label == lab);
                }
                break;
            case DetailSource::Normal: {
                const auto a = StatsEngine::classifyActivity(e);
                keep = (a.type == StatsEngine::ActivityType::Normal && a.label == lab);
                break;
            }
        }
        if (keep) out.push_back(&e);
    }
    return out;
}

std::vector<urlreport::Group> MainWindow::groupsFor(QTableWidget* table, DetailSource src,
                                                    const std::vector<int>& rows) const {
    std::vector<urlreport::Group> groups;
    groups.reserve(rows.size());
    for (int r : rows) {
        auto* it = table->item(r, 0);
        if (!it) continue;
        const QString label = it->data(Qt::UserRole).isValid()
                                  ? it->data(Qt::UserRole).toString() : it->text();
        groups.push_back({label, matchesFor(src, label)});
    }
    return groups;
}

void MainWindow::openDetail(DetailSource src, const QString& label) {
    if (label.isEmpty() || entries_.empty()) return;
    QString prefix;
    switch (src) {
        case DetailSource::Url:     prefix = "URL";       break;
        case DetailSource::Referer: prefix = "Référent";  break;
        case DetailSource::Attack:  prefix = "Catégorie"; break;
        case DetailSource::Normal:  prefix = "Activité";  break;
    }
    DetailDialog dlg(prefix + " : " + label, siteSelector_->currentText(),
                     matchesFor(src, label), this);
    dlg.exec();
}

void MainWindow::wireDetailTable(QTableWidget* table, DetailSource src) {
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    table->setToolTip("Double-cliquez une ligne pour le détail • "
                      "clic droit : copier / exporter la sélection");

    connect(table, &QTableWidget::cellDoubleClicked, this, [this, table, src](int row, int) {
        if (auto* it = table->item(row, 0)) {
            const QString label = it->data(Qt::UserRole).isValid()
                                      ? it->data(Qt::UserRole).toString() : it->text();
            openDetail(src, label);
        }
    });

    connect(table, &QWidget::customContextMenuRequested, this, [this, table, src](const QPoint& p) {
        std::vector<int> rows;
        for (const auto& idx : table->selectionModel()->selectedRows())
            rows.push_back(idx.row());
        if (rows.empty()) return;
        std::sort(rows.begin(), rows.end());
        const auto groups = groupsFor(table, src, rows);
        QMenu menu(this);
        QAction* copyAct = menu.addAction(QString("Copier les infos (%1 ligne(s))").arg(rows.size()));
        QAction* csvAct  = menu.addAction("Exporter en CSV…");
        QAction* chosen  = menu.exec(table->viewport()->mapToGlobal(p));
        if (chosen == copyAct)
            QApplication::clipboard()->setText(urlreport::groupsText(groups));
        else if (chosen == csvAct)
            urlreport::saveCsv(this, "export.csv", urlreport::groupsCsv(groups));
    });
}

void MainWindow::goToTab(const QString& tabText) {
    if (!tabs_) return;
    for (int i = 0; i < tabs_->count(); ++i) {
        if (tabs_->tabText(i) == tabText) {
            tabs_->setCurrentIndex(i);
            return;
        }
    }
}

void MainWindow::onSearch() {
    searchTable_->setRowCount(0);
    const QString q = searchEdit_->text().trimmed();
    if (q.isEmpty() || entries_.empty()) { searchInfo_->setText(""); return; }

    const std::string needle = q.toLower().toStdString();
    bool numeric = false;
    const int code = q.toInt(&numeric);

    std::vector<const LogEntry*> matches;
    for (const auto& e : entries_) {
        const bool m = (numeric && e.status == code)
            || lowerStr(e.ip).find(needle)        != std::string::npos
            || lowerStr(e.url).find(needle)       != std::string::npos
            || lowerStr(e.userAgent).find(needle) != std::string::npos
            || e.date.find(needle)                != std::string::npos;
        if (m) {
            matches.push_back(&e);
            if (matches.size() >= 2000) break;
        }
    }

    searchTable_->setRowCount(static_cast<int>(matches.size()));
    for (int i = 0; i < static_cast<int>(matches.size()); ++i) {
        const LogEntry& e = *matches[i];
        searchTable_->setItem(i, 0, new QTableWidgetItem(QString::fromStdString(e.date)));
        searchTable_->setItem(i, 1, new QTableWidgetItem(
            e.hour >= 0 ? QString::asprintf("%02dh", e.hour) : QString("-")));
        searchTable_->setItem(i, 2, new QTableWidgetItem(QString::fromStdString(e.ip)));
        searchTable_->setItem(i, 3, new QTableWidgetItem(QString::number(e.status)));
        searchTable_->setItem(i, 4, new QTableWidgetItem(QString::fromStdString(e.method)));
        searchTable_->setItem(i, 5, new QTableWidgetItem(QString::fromStdString(e.url)));
        searchTable_->setItem(i, 6, new QTableWidgetItem(QString::fromStdString(e.userAgent)));
    }
    searchInfo_->setText(QString("%1 résultat(s)%2")
        .arg(matches.size())
        .arg(matches.size() >= 2000 ? " (limité à 2000)" : ""));
}

void MainWindow::onCleanCache() {
    QStringList names;
    QVector<QPair<QString, QString>> colSites;   // (nom, source_id) pour morfCollector
    for (const auto& s : config_.sites) {
        names << QString::fromStdString(s.name);
        colSites.append({ QString::fromStdString(s.name), QString::fromStdString(s.id) });
    }
    // URL déjà connue (endpoint configuré ou capté par l'écouteur), sans découverte bloquante.
    const QString url = config_.collectorUrl.empty()
        ? collectorUrl_ : QString::fromStdString(config_.collectorUrl);
    CacheCleanupDialog dlg(QString::fromStdString(config_.cacheRoot), names, colSites, url, this);
    dlg.exec();
}

void MainWindow::onCoherenceCheck() {
    if (!configError_.isEmpty() || config_.sites.empty()) {
        QMessageBox::information(this, "Contrôle de cohérence",
            "Aucun site configuré. Ajoutez au moins un site (Fichier → Configuration…).");
        return;
    }
    // Collecteur de LECTURE : endpoint configuré, sinon capté par l'écouteur. Pas
    // de découverte bloquante ici (l'écouteur permanent alimente collectorSeen_).
    const QString url = config_.collectorUrl.empty()
        ? collectorUrl_ : QString::fromStdString(config_.collectorUrl);
    CoherenceDialog dlg(config_, url, collectorSeen_, this);
    dlg.exec();
}

void MainWindow::onHelp() {
    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle("Aide - SiteWatch");
    box.setTextFormat(Qt::RichText);
    box.setText(
        "<b>Prise en main</b>"
        "<ol>"
        "<li><b>Fichier → Configuration…</b> : déclarez vos sites (serveur SFTP, "
        "utilisateur, clé SSH ou mot de passe, jeton d'API cPanel, nom du site). "
        "L'onglet <b>morfCollector</b> y règle la conservation des journaux sur le "
        "réseau (adresse du collecteur, heure de collecte).</li>"
        "<li><b>Analyse → Télécharger les logs du site</b> (Ctrl+D) récupère les "
        "nouveaux journaux puis les analyse ; <b>Analyser le site</b> (F5) traite "
        "ceux déjà en cache.</li>"
        "<li><b>Analyse → Tout synchroniser</b> traite <b>tous</b> les sites en une "
        "passe : <b>via morfCollector</b> (copies conservées sur le Pi) ou "
        "<b>en direct</b> (SFTP depuis l'hébergeur).</li>"
        "<li>Choisissez la <b>période</b> en haut à droite - tous les onglets se "
        "recalculent.</li>"
        "<li>Naviguez entre les onglets depuis <b>Affichage → Aller à</b> : "
        "<b>Sites</b>, Santé, Robots, Sécurité, Activité WP, Top pages, Référents, "
        "<b>URLs</b>, Graphiques, <b>Recherche</b> (Ctrl+F) et <b>Copies locales</b>.</li>"
        "<li><b>Sites</b> donne la vue globale : priorité, points d'attention et "
        "action recommandée.</li>"
        "<li><b>Copies locales</b> : consulter, exporter ou supprimer les journaux "
        "conservés par morfCollector, et déclencher une collecte à la demande.</li>"
        "<li><b>Double-cliquez</b> une ligne (Sécurité, Activité WP, Top pages, "
        "Référents, URLs, Recherche) pour son détail (IP, User-Agents, URLs, "
        "horaires…) ; <b>clic droit</b> pour copier / exporter la sélection "
        "(presse-papier ou CSV).</li>"
        "</ol>");
    box.exec();
}

void MainWindow::onAbout() {
    QMessageBox::about(this, "À propos de SiteWatch",
        QString(
            "<b>SiteWatch %1</b><br>"
            "Analyseur de logs Apache/LiteSpeed pour l'administration et la "
            "supervision de sites web.<br><br>"
            "Analyse locale des <code>.gz</code>, téléchargement SFTP, tableau de "
            "santé, détection de robots et d'attaques.<br><br>"
            "Peut confier la conservation des journaux à <b>morfCollector</b> sur le "
            "réseau local (sinon, téléchargement direct depuis l'hébergeur).<br><br>"
            "Conçu pour l'hébergement <b>o2switch</b> (pare-feu SSH cPanel, "
            "découpage mensuel des logs) - adaptable à d'autres hébergeurs.<br><br>"
            "© 2026 <b>morfredus</b><br>"
            "<span style=\"color:#888;\">Licensed under the GNU GPL v3</span>")
            .arg(SITEWATCH_VERSION));
}

void MainWindow::fillHealth(const Stats& s) {
    const long total = s.totalRequests;

    const long attacks = sumAttacks(s);
    const long google = botOf(s, "Google");
    const long ai = aiBots(s);
    auto ratio = [&](long n) { return total > 0 ? 100.0 * n / total : 0.0; };

    // Un indicateur : état (0 vert, 1 orange, 2 rouge), titre, valeur, remarque.
    struct Ind { int st; QString title; QString val; QString note; };
    std::vector<Ind> inds;

    { int st = (s.errors500 == 0) ? 0 : (s.errors500 <= 10) ? 1 : 2;
      inds.push_back({st, "Erreurs 500", num(s.errors500),
          st == 0 ? "Aucune erreur serveur" : "Erreurs serveur à surveiller"}); }

    { double p = ratio(attacks); int st = (p < 1.0) ? 0 : (p < 5.0) ? 1 : 2;
      inds.push_back({st, "Tentatives d'attaque",
          QString("%1 (%2)").arg(num(attacks), pct(attacks, total)),
          st == 0 ? "Niveau de sondage normal" : "Activité malveillante élevée"}); }

    { double p = ratio(s.errors404); int st = (p < 2.0) ? 0 : (p < 10.0) ? 1 : 2;
      inds.push_back({st, "Erreurs 404",
          QString("%1 (%2)").arg(num(s.errors404), pct(s.errors404, total)),
          st == 0 ? "Peu de liens cassés" : "Beaucoup de pages introuvables"}); }

    { int st = 0;
      inds.push_back({st, "Activité Google", num(google) + " requêtes",
          google > 0 ? "Googlebot explore le site" : "Googlebot n'a pas visité le site"}); }

    inds.push_back({0, "Robots IA", num(ai) + " requêtes",
                    "Claude, OpenAI, Perplexity (informatif)"});

    // Verdict global = même calcul que l'onglet Sites.
    const int worst = healthLevel(s);

    QString text, state;
    auto withDot = [](int lvl, const QString& words) {
        return icons::span(icons::Glyph::Dot, stateHex(lvl), 18) + "  " + words;
    };
    if (total == 0) {
        text = "Aucune donnée à analyser sur cette période.";
        state = "neutral";
    } else if (worst == 2) {
        text = withDot(2, "Attention - anomalies détectées");
        state = "danger";
    } else if (worst == 1) {
        text = withDot(1, "Quelques anomalies");
        state = "warn";
    } else {
        text = withDot(0, "Aucune anomalie détectée");
        state = "ok";
    }
    verdictLabel_->setText(text);
    // Change l'état puis force la ré-application du QSS (propriété dynamique).
    verdictLabel_->setProperty("state", state);
    verdictLabel_->style()->unpolish(verdictLabel_);
    verdictLabel_->style()->polish(verdictLabel_);

    // Reconstruit la liste des indicateurs.
    while (QLayoutItem* item = healthList_->takeAt(0)) {
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    for (size_t i = 0; i < inds.size(); ++i) {
        const auto& ind = inds[i];
        auto* row = new QFrame;
        row->setObjectName("panel");
        row->setProperty("healthIndex", static_cast<int>(i));
        row->setCursor(Qt::PointingHandCursor);
        row->setToolTip("Double-cliquez pour ouvrir l'onglet correspondant");
        row->installEventFilter(this);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(12, 8, 12, 8);
        auto* dotLbl = new QLabel(icons::ch(icons::Glyph::Dot));
        dotLbl->setFont(icons::font(14));
        dotLbl->setStyleSheet("color:" + stateHex(ind.st) + ";");
        h->addWidget(dotLbl);
        auto* titleLbl = new QLabel("<b>" + ind.title + "</b>");
        titleLbl->setMinimumWidth(180);
        h->addWidget(titleLbl);
        auto* valLbl = new QLabel(ind.val);
        valLbl->setMinimumWidth(140);
        h->addWidget(valLbl);
        auto* noteLbl = new QLabel(ind.note);
        noteLbl->setProperty("muted", true);
        h->addWidget(noteLbl);
        h->addStretch();
        // Les libellés laissent passer les clics vers le cadre (pour le double-clic).
        for (QLabel* l : {dotLbl, titleLbl, valLbl, noteLbl})
            l->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        healthList_->addWidget(row);
    }
}

bool MainWindow::eventFilter(QObject* obj, QEvent* event) {
    if (event->type() == QEvent::MouseButtonDblClick) {
        const QVariant idx = obj->property("healthIndex");
        if (idx.isValid()) {
            navigateHealth(idx.toInt());
            return true;
        }
    }
    return QMainWindow::eventFilter(obj, event);
}

void MainWindow::navigateHealth(int index) {
    switch (index) {
        case 0: tabs_->setCurrentWidget(securityTable_); break;        // Erreurs 500
        case 1: tabs_->setCurrentWidget(urlsTab_);                     // Tentatives d'attaque
                if (urlFilter_) urlFilter_->setCurrentIndex(1);
                break;
        case 2: tabs_->setCurrentWidget(urlsTab_);                     // Erreurs 404
                if (urlFilter_) urlFilter_->setCurrentIndex(3);
                break;
        case 3: tabs_->setCurrentWidget(robotsTab_); break;            // Activité Google
        case 4: tabs_->setCurrentWidget(robotsTab_); break;            // Robots IA
        default: break;
    }
}

void MainWindow::fillRobotsTree(const Stats& s) {
    robotsTree_->clear();
    const long total = s.totalRequests;
    for (const auto& cat : kRobotCategories) {
        long subtotal = 0;
        std::vector<std::pair<QString, long>> children;
        for (const QString& engine : cat.engines) {
            auto it = s.botCounts.find(engine.toStdString());
            long n = (it != s.botCounts.end()) ? it->second : 0;
            if (n > 0) { children.emplace_back(engine, n); subtotal += n; }
        }
        if (subtotal == 0) continue;

        auto* parent = new QTreeWidgetItem(robotsTree_);
        parent->setText(0, cat.name);
        parent->setText(1, num(subtotal));
        parent->setText(2, pct(subtotal, total));
        parent->setTextAlignment(1, Qt::AlignRight);
        parent->setTextAlignment(2, Qt::AlignRight);
        QFont f = parent->font(0); f.setBold(true);
        for (int c = 0; c < 3; ++c) parent->setFont(c, f);

        std::sort(children.begin(), children.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });
        for (const auto& [name, n] : children) {
            auto* child = new QTreeWidgetItem(parent);
            child->setText(0, name);
            child->setText(1, num(n));
            child->setText(2, pct(n, total));
            child->setTextAlignment(1, Qt::AlignRight);
            child->setTextAlignment(2, Qt::AlignRight);
        }
        parent->setExpanded(true);
    }
}

void MainWindow::fillTopRobots(const Stats& s) {
    auto rows = sortedByValue(s.botCounts, 8);
    topRobotsTable_->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        topRobotsTable_->setItem(i, 0,
            new QTableWidgetItem(QString("%1. %2").arg(i + 1).arg(rows[i].first)));
        auto* c = new QTableWidgetItem(num(rows[i].second));
        c->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        topRobotsTable_->setItem(i, 1, c);
        auto* p = new QTableWidgetItem("(" + pct(rows[i].second, s.totalRequests) + ")");
        p->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        p->setForeground(QColor(Theme::instance().color("textMuted")));
        topRobotsTable_->setItem(i, 2, p);
    }
}

void MainWindow::rebuildDonut(const Stats& s) {
    auto* series = new QPieSeries;
    series->setHoleSize(0.42);   // trou plus petit -> anneau plus épais
    series->setPieSize(0.82);    // diamètre plus grand -> donut plus lisible
    std::vector<QColor> sliceColors;
    for (const auto& cat : kRobotCategories) {
        long subtotal = 0;
        for (const QString& engine : cat.engines) {
            auto it = s.botCounts.find(engine.toStdString());
            if (it != s.botCounts.end()) subtotal += it->second;
        }
        if (subtotal == 0) continue;
        series->append(QString("%1 (%2)").arg(cat.name, pct(subtotal, s.totalRequests)),
                       static_cast<double>(subtotal));
        sliceColors.emplace_back(cat.color);
    }

    auto* chart = new QChart;
    chart->setTheme(Theme::instance().isDark() ? QChart::ChartThemeDark
                                               : QChart::ChartThemeLight);
    chart->addSeries(series);

    // Après addSeries : le thème du graphique a pu réattribuer les couleurs.
    // On (ré)impose les couleurs de catégorie + la séparation ton surface.
    const QColor sep(Theme::instance().color("surface"));
    const auto slices = series->slices();
    for (int i = 0; i < slices.size() && i < static_cast<int>(sliceColors.size()); ++i) {
        slices[i]->setColor(sliceColors[i]);
        slices[i]->setLabelVisible(false);
        slices[i]->setPen(QPen(sep, 2));
    }
    chart->legend()->setVisible(true);
    chart->legend()->setAlignment(Qt::AlignRight);
    chart->setBackgroundVisible(false);
    chart->setMargins(QMargins(0, 0, 0, 0));

    auto* view = new QChartView(chart);
    view->setRenderHint(QPainter::Antialiasing);
    view->setMinimumHeight(200);
    replaceLast(donutPanel_->layout(), view);
}

void MainWindow::onChartChanged() { rebuildChart(); }

void MainWindow::rebuildChart() {
    QString title;
    std::vector<std::pair<QString, const std::map<std::string, long>*>> defs;
    switch (chartSelector_->currentIndex()) {
        case 0: title = "Évolution du trafic";
                defs = {{"Humains", &lastStats_.dailyHumans},
                        {"Robots",  &lastStats_.dailyBots}}; break;
        case 1: title = "Robots IA";  defs = {{"Robots IA",  &lastStats_.dailyAI}}; break;
        case 2: title = "Robots SEO"; defs = {{"Robots SEO", &lastStats_.dailySEO}}; break;
        case 3: title = "Erreurs 404"; defs = {{"Erreurs 404", &lastStats_.daily404}}; break;
        case 4: title = "Activité WordPress"; defs = {{"Activité WP", &lastStats_.dailyNormal}}; break;
        case 5: title = "Tentatives d'attaque"; defs = {{"Attaques", &lastStats_.dailyAttacks}}; break;
    }

    std::set<std::string> dateSet;
    for (const auto& [name, m] : defs)
        for (const auto& [d, c] : *m) dateSet.insert(d);
    std::vector<std::string> dates(dateSet.begin(), dateSet.end());

    if (dates.empty()) {
        auto* empty = new QLabel("Aucune donnée à afficher pour ce graphique sur la période sélectionnée.");
        empty->setAlignment(Qt::AlignCenter);
        empty->setMinimumHeight(320);
        empty->setProperty("muted", true);
        replaceLast(chartTab_->layout(), empty);
        return;
    }

    auto* chart = new QChart;
    chart->setTheme(Theme::instance().isDark() ? QChart::ChartThemeDark
                                               : QChart::ChartThemeLight);
    chart->setTitle(title);
    chart->setBackgroundVisible(false);
    double maxY = 0.0;
    for (const auto& [name, m] : defs) {
        auto* serie = new QLineSeries;
        serie->setName(name);
        serie->setPointsVisible(true);
        for (size_t i = 0; i < dates.size(); ++i) {
            auto it = m->find(dates[i]);
            const double y = it != m->end() ? static_cast<double>(it->second) : 0.0;
            maxY = std::max(maxY, y);
            serie->append(static_cast<double>(i), y);
        }
        chart->addSeries(serie);
    }
    chart->createDefaultAxes();
    if (auto axes = chart->axes(Qt::Horizontal); !axes.empty()) {
        if (auto* axis = qobject_cast<QValueAxis*>(axes.first())) {
            axis->setRange(dates.size() == 1 ? -0.5 : 0.0,
                           dates.size() == 1 ? 0.5 : static_cast<double>(dates.size() - 1));
            axis->setTickCount(static_cast<int>(std::min<size_t>(dates.size(), 8)) + 1);
        }
    }
    if (auto axes = chart->axes(Qt::Vertical); !axes.empty()) {
        if (auto* axis = qobject_cast<QValueAxis*>(axes.first())) {
            axis->setRange(0.0, std::max(1.0, maxY * 1.15));
        }
    }
    chart->legend()->setVisible(true);

    auto* view = new QChartView(chart);
    view->setRenderHint(QPainter::Antialiasing);
    view->setMinimumHeight(320);
    replaceLast(chartTab_->layout(), view);
}
