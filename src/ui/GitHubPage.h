/*
 * SiteWatch
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once
#include <QJsonObject>
#include <QVector>
#include <QMap>
#include <QWidget>
#include <QPointer>
#include <functional>
#include <memory>
#include "config/Config.h"

class QTableWidget;
class QLabel;
class QPushButton;
class QComboBox;
class GitHubAuthorityStore;

class GitHubPage : public QWidget {
    Q_OBJECT
public:
    explicit GitHubPage(QWidget* parent = nullptr);
    ~GitHubPage() override;

    void setConfig(const Config& cfg);
    void setCollectorUrl(const QString& url);
    void setAnalyticsUrl(const QString& url);
    void setDiscoveredPeers(const QMap<QString, QString>& collectors,
                            const QMap<QString, QString>& analytics);
    void setNotice(const QString& text);
    void refresh();
    void publishToAnalytics();
    // Verse des instantanes DEJA LUS (par un fil de travail) dans le magasin, rafraichit et
    // republie. Retourne le nombre de jours nouveaux.
    int applyCatchUp(const QVector<QJsonObject>& snapshots);

signals:
    void openAnalyticsRequested();
    void collectorChosen(const QString& url);
    void analyticsChosen(const QString& url);
    void pushConfigRequested();
    // Travail en cours : la fenetre principale affiche l'animation et la progression.
    void activityStarted(const QString& text);
    void activityStep(const QString& text, int percent);
    void activityEnded();

private:
    // Annonce un travail pour la duree de sa portee et bloque les boutons qui le relanceraient.
    struct Activity {
        Activity(GitHubPage* page, const QString& text, bool lockButtons = true);
        ~Activity();
        QPointer<GitHubPage> page;   // nul si la page est detruite avant la fin du travail
        bool lock;
    };
    using ActivityPtr = std::shared_ptr<Activity>;
    // `work` tourne hors de l'interface (ni widget ni SQLite), `done` revient dans l'interface.
    void run(std::function<void()> work, std::function<void()> done);
    void catchUp(ActivityPtr activity, std::function<void(int newDays)> then);
    void acknowledge(const QVector<QJsonObject>& snapshots);
    void step(const QString& text, int done, int total);
    void setActionsEnabled(bool enabled);
    bool ensureStore();
    void collectNow();
    void pullFromCollector();
    void publishAuthority(std::function<void(const QString&)> then = {});
    void rebuildPeerCombos();
    void updatePeerLabels();

    Config  config_;
    QString collectorUrl_;
    QString analyticsUrl_;
    QMap<QString, QString> collectors_;
    QMap<QString, QString> analytics_;
    std::unique_ptr<GitHubAuthorityStore> store_;

    QLabel*       status_ = nullptr;
    QLabel*       collectorLabel_ = nullptr;
    QLabel*       analyticsLabel_ = nullptr;
    QLabel*       next_ = nullptr;
    QComboBox*    collectorPick_ = nullptr;
    QComboBox*    analyticsPick_ = nullptr;
    QPushButton*  analyticsBtn_ = nullptr;
    QPushButton*  collectBtn_ = nullptr;
    QPushButton*  catchUpBtn_ = nullptr;
    QPushButton*  pushBtn_ = nullptr;
    QTableWidget* table_ = nullptr;
    QString       storePath_;
    bool          fillingPeers_ = false;
    int           locks_ = 0;
};
