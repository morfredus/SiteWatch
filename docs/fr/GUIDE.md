# Guide utilisateur - SiteWatch

Ce guide explique la configuration et l'utilisation quotidienne de SiteWatch.
Pour l'installation, voir le [README](../../README.md) ; pour compiler depuis les
sources, voir [Compiler depuis les sources](COMPILATION.md).
Sous **Linux**, suivre le guide dédié
[Installer et lancer SiteWatch sous Linux](INSTALL_LINUX.md).
Sous **Windows**, pour débuter, suivre le guide
[Compiler SiteWatch quand on débute](BUILD_FOR_BEGINNERS.md).
En cas de message « aucun log trouvé », voir le
[guide de dépannage du téléchargement](DEPANNAGE_LOGS.md).
Pour les évolutions envisagées, consulter la [roadmap](../../ROADMAP.md).

---

## 1. Premier démarrage

Au tout premier lancement, aucun site n'est configuré. La barre de statut invite
à ouvrir **Fichier → Configuration…**.

SiteWatch range ses données dans l'emplacement standard du système :

| Élément | Windows | Linux |
|---|---|---|
| Configuration (`config.json`) | `%LOCALAPPDATA%\SiteWatch` | `~/.config/SiteWatch` |
| Cache des logs (par défaut) | `%LOCALAPPDATA%\SiteWatch\cache` | `~/.local/share/SiteWatch/cache` |

Le mot de passe et le jeton d'API ne sont stockés **que** dans ce fichier local
(jamais synchronisé, jamais versionné).

---

## 2. Configuration d'un site

Ouvrir **Fichier → Configuration…** (raccourci `Ctrl+,`).

### Emplacement des données

En haut, le champ **Cache des données** définit où sont stockés les logs
téléchargés. Bouton **Parcourir…** pour choisir, **Par défaut** pour revenir à
l'emplacement recommandé.

### Ajouter un site

Cliquer **+ Ajouter**, puis renseigner :

| Champ | Description |
|---|---|
| **Nom du site** | Le domaine **avec son extension**, ex. `monsite.fr`. Sert d'identifiant **et** à déduire automatiquement les fichiers de logs à télécharger. |
| **Serveur SFTP** | L'hôte SSH, ex. `serveur.o2switch.net`. |
| **Utilisateur** | Le compte SSH/cPanel. |
| **Clé SSH** | Chemin de la **clé privée** (bouton *Parcourir…*). Recommandé. |
| **Mot de passe** | Optionnel - utilisé en secours si la clé échoue (icône 👁 pour afficher). |
| **Dossier distant des logs** | Ex. `/home2/utilisateur/logs`. |
| **Jeton d'API cPanel** | Pour l'ouverture automatique du pare-feu o2switch (icône 👁). Laisser **vide** pour un autre hébergeur. |
| **Filtre des logs (avancé)** | Laisser **vide** pour o2switch. Voir §6 pour un autre hébergeur. |

L'indicateur devant chaque site : 🟠 à tester · 🟢 configuration valide · 🔴 erreur.

### Tester la connexion

Le bouton **Tester la connexion** valide immédiatement la configuration :

```
✓ Connexion SSH
✓ Lecture du dossier (92 fichiers)
✓ Préfixe détecté : monsitefr
✓ 4 fichier(s) pour ce site
Dernière connexion : 06/07/2026 22:10
```

En cas d'échec, le message indique l'étape fautive (pare-feu, connexion, auth).

Cliquer **Enregistrer** pour valider. **Envoyer la config** (onglets Sites,
GitHub ou morfCollector) enregistre *et* pousse la configuration : ensuite
morfCollector collecte tout seul à l'heure prévue.

### GitHub

L'onglet **GitHub** suit des dépôts (vues, clones, téléchargements), distinct
des sites Web. Indiquer le propriétaire et le jeton, cliquer **Lister les
dépôts**, cocher ceux à suivre, puis **Envoyer la config**.

**Collecter maintenant** interroge GitHub tout de suite, enregistre la vérité
dans SiteWatch, complète les absences depuis morfCollector, puis actualise
l'écran. **Actualiser** relit seulement le déjà connu. morfAnalytics reçoit
cette consolidation (`POST /github/ingest`) et n'analyse rien d'autre.

Pendant tout travail (rattrapage depuis morfCollector, téléchargement SFTP, analyse,
collecte ou publication GitHub), la barre du bas indique, à gauche,
l'étape en cours, le temps écoulé et, quand le total est connu, une barre de progression.

**Rapatrier depuis le collecteur** récupère les instantanés `github-traffic/1`
que morfCollector a déjà archivés sur le Pi, **sans appeler l'API GitHub** : il
fonctionne donc même sans jeton local, et fait remonter les collectes
quotidiennes accumulées pendant que SiteWatch était fermé. SiteWatch les range
dans sa propre base, puis republie la vérité consolidée vers morfAnalytics. Le
message final indique combien d'instantanés ont été lus.

Le jeton reste dans la config locale de SiteWatch, jamais dans le manifeste.

### Confier la collecte à morfCollector (facultatif)

L'onglet **morfCollector** de la configuration permet de déléguer le
téléchargement quotidien des journaux à un service **morfCollector** présent sur
le réseau (par exemple un Raspberry Pi allumé en permanence). SiteWatch continue
de fonctionner sans lui : c'est un complément, pas une dépendance.

- **Adresse du collecteur** : laisser vide pour la découverte automatique sur le
  réseau, ou saisir l'adresse (ex. `http://pi4fred:8792`). **Se connecter**
  affiche l'état ; **Envoyer la config** confie les sites au collecteur.
- **Collecte quotidienne à** : l'heure (heure du collecteur) à laquelle les
  journaux sont récupérés une fois par jour.
- **Panneau d'état** : la synthèse du service et le **tableau des sites confiés**
  indiquent, pour chaque site, son état côté collecteur et le nombre de fichiers
  déjà téléchargés. Une source en *identifiants refusés* signale des secrets à
  renvoyer (bouton **Envoyer la config**).
- **Collecter maintenant** : lance une collecte immédiate de tous les sites, en
  plus de la collecte programmée.
- **Réinitialiser** : efface les copies conservées sur le collecteur puis les
  re-télécharge depuis l'hébergeur. Le cache local de SiteWatch n'est pas touché.

L'onglet **Copies locales** (fenêtre principale) recopie ensuite ces fichiers
dans le cache local pour analyse.

---

## 3. Authentification SSH (o2switch)

o2switch exige une **clé SSH autorisée** et l'**ouverture du pare-feu**.

1. **Clé SSH** - dans le cPanel : *Sécurité → Accès SSH → Gérer les clés SSH*.
   Générer ou importer une clé, **l'autoriser**, télécharger la **clé privée**,
   puis indiquer son chemin dans le champ *Clé SSH*. La clé publique `.pub` est déduite
   automatiquement si elle est absente.
2. **Jeton d'API cPanel** - dans le cPanel : *Sécurité → Gérer les jetons d'API*.
   Créer un jeton et le coller dans le champ *Jeton d'API cPanel*. SiteWatch
   s'en sert pour autoriser l'IP publique locale (souvent dynamique) avant
   chaque synchro.

> Sans jeton, le port SSH reste fermé par le pare-feu o2switch et la connexion
> échoue (« Connexion TCP impossible »).

---

## 4. Utilisation quotidienne

### Télécharger les logs / Analyser

- **Télécharger les logs** : ouvre le pare-feu, télécharge les nouveaux logs
  (barre de progression), puis analyse. Les fichiers déjà présents et inchangés
  ne sont jamais retéléchargés.
- **Analyser** : (re)analyse les logs déjà en cache, sans connexion réseau.

À la fin (ou en cas de problème), un **bandeau coloré** s'affiche sous la barre
d'outils, sans bloquer l'application :

| Couleur | Signification |
|---|---|
| 🟢 **Vert** | Succès : nombre de fichiers téléchargés, ou « déjà à jour ». |
| 🟠 **Orange** | Avertissement : aucun log présent, ou des logs existent mais aucun ne correspond au filtre. |
| 🔴 **Rouge** | Erreur : connexion impossible, pare-feu refusé, ou dossier distant illisible. |

Quand des logs existent mais ne correspondent pas au filtre, SiteWatch peut
proposer un bouton **« Utiliser ce filtre : … »** : un clic enregistre le filtre
proposé et relance aussitôt le téléchargement. Détails et exemples :
[guide de dépannage du téléchargement](DEPANNAGE_LOGS.md).

### Période

En haut à droite : deux dates + un menu de raccourcis (Aujourd'hui, 7/30 jours,
ce mois, mois dernier, cette/année dernière, personnalisé). **Tous les onglets
se recalculent** selon la période choisie.

### Les onglets

| Onglet | Contenu |
|---|---|
| **Sites** | Vue globale de tous les sites : état, priorité, points d'attention, action recommandée et synthèse. **Double-cliquer** un site pour ouvrir son analyse détaillée. |
| **Santé** | Verdict global 🟢/🟠/🔴 + indicateurs. **Double-cliquer** un indicateur pour sauter à l'onglet concerné (avec le bon filtre). |
| **Robots** | Robots par catégorie (IA / moteurs / SEO / divers) avec %, donut de répartition et top robots. |
| **Sécurité** | Tentatives d'attaque + erreurs 404/403/500, avec pastilles 🔴/🟠. |
| **Activité WP** | Activité WordPress légitime (admin-ajax, REST, wp-login, wp-admin) avec %. |
| **Top pages** | Vraies pages consultées (assets techniques filtrés). |
| **Référents** | Provenance (Direct, Google, Bing, DuckDuckGo, réseaux sociaux…). |
| **URLs** | Menu **Affichage** : toutes / attaques probables / fonctionnement WordPress / erreurs 404 / requêtes système. |
| **Graphiques** | Évolution (trafic, robots IA, robots SEO, 404, activité WP, attaques). |
| **Recherche** | Recherche par IP, URL, robot, date (`2026-07-06`) ou code HTTP. |

### Détail au double-clic (tous les onglets)

**Double-cliquer** n'importe quelle ligne des onglets **Sécurité**, **Activité
WP**, **Top pages**, **Référents**, **URLs** ou **Recherche** : une fenêtre
affiche le détail des entrées correspondantes - IP, User-Agents, codes HTTP,
URLs, référents, répartition horaire et évolution par jour. Le **site concerné**
est rappelé en haut de la fenêtre.

Selon l'onglet, le détail porte sur : l'URL (Top pages, URLs), la catégorie
d'attaque ou l'erreur (Sécurité), l'activité WordPress (Activité WP), la
provenance (Référents), ou l'URL du résultat (Recherche).

Pour un exemple réel d'investigation, lire les
[études de cas](CASE_STUDIES.md). Le premier cas montre comment des 404
peu visibles dans les logs bruts ont permis d'identifier une extension WordPress
devenue inutile.

### Copier / exporter

**Clic droit** sur une ou plusieurs lignes sélectionnées (Ctrl+clic) de n'importe
quel onglet : **Copier les infos** (presse-papier) ou **Exporter en CSV…**
(format international). Dans la fenêtre de détail, le clic droit sur un tableau
copie/exporte la sélection, et les boutons **Copier tout** / **Exporter tout**
reprennent l'ensemble.

### Apparence (thème clair / sombre)

Le menu **Affichage → Thème** propose trois choix :

| Choix | Effet |
|---|---|
| **Système** *(par défaut)* | Suit automatiquement l'apparence claire ou sombre du système d'exploitation, et s'adapte si celle-ci change. |
| **Clair** | Force le thème clair, quel que soit le réglage du système. |
| **Sombre** | Force le thème sombre, quel que soit le réglage du système. |

Le choix est mémorisé et réappliqué au prochain démarrage.

---

## 5. Outils

- **Onglet Sites** : affiche la supervision globale de tous les sites sur la
  période courante. Double-cliquer un site pour ouvrir son analyse détaillée.
- **Outils → Effacer des logs téléchargés…** : supprime des `.gz` du cache. Filtre
  par site (ou tous), par étendue (tout / antérieurs à un mois / période), avec
  une liste cochable pour affiner. Confirmation avant suppression.
- **Fichier → Contrôle de cohérence…** (ou bouton **Cohérence** de la vue Sites) :
  confronte, pour chaque fichier de chaque site, ses **trois** états - le fichier
  chez o2switch (source primaire), la copie du **collecteur** morfCollector
  sélectionné, et le fichier du **cache local**. Le contrôle ne lit que des
  **métadonnées** (tailles, aucun `.gz` téléchargé pour vérifier). Il repose sur la
  **taille** : les logs mensuels o2switch sont des `.gz` qui se complètent au fil
  du mois, la taille suffit à distinguer une copie à jour d'une copie en retard.

  Chaque ligne porte un état : *à jour*, *collecteur en retard*, *cache SiteWatch
  en retard*, *absent du collecteur*, *absent du cache*, *source o2switch
  inaccessible*, *collecteur inaccessible* ou *divergence inexpliquée*. Une source
  injoignable donne un contrôle **partiel** (jamais « absent ») ; un vieux mois
  purgé du serveur mais conservé reste *à jour (archivé)*. Rien n'est réparé
  automatiquement : selon le cas, un bouton propose de **remplir depuis le
  collecteur**, de **télécharger en direct** ou de **relancer la collecte** - c'est
  vous qui déclenchez. Avec plusieurs collecteurs, le contrôle porte sur celui
  choisi pour la lecture ; les autres sont mentionnés pour information.

---

## 6. Adapter à un autre hébergeur

SiteWatch cible o2switch mais reste ouvert :

1. **Pare-feu** : laisser le champ *Jeton d'API cPanel* **vide** → connexion SSH
   directe, sans étape d'autorisation.
2. **Nommage des logs** : si l'hébergeur nomme ses fichiers autrement, renseigner
   le champ **Filtre des logs (avancé)** avec un motif que le nom de fichier doit
   **contenir** (ex. `monsite.fr` ou `access`). Cela remplace la détection
   automatique o2switch.

   Souvent, vous n'avez rien à calculer vous-même : lancez **Télécharger les
   logs**, et si aucun fichier ne correspond, SiteWatch **propose directement le
   bon filtre** avec un bouton **« Utiliser ce filtre »**. Voir le
   [guide de dépannage du téléchargement](DEPANNAGE_LOGS.md).

---

## 7. Aide

### Analyses avancées avec morfAnalytics

Si morfAnalytics est détecté sur le réseau local, le bouton **Analyses avancées**
est disponible en haut de SiteWatch. Il transmet la synthèse de l'analyse en
cours puis ouvre la page dédiée. Après une courte synchronisation automatique,
elle présente notamment les erreurs HTTP, robots, pages touchées et tentatives
sensibles, ainsi que les jours qui ont concentré ces événements. Pour rester
rapide même avec des journaux volumineux, seuls les 20 éléments les plus
significatifs de chaque classement et les 90 derniers jours sont transmis. En
l'absence du service, le bouton reste grisé et explique pourquoi. Ces données
agrégées permettent à morfAnalytics de comparer les analyses successives,
détecter des pics et signaler les nouveaux robots, sans lui donner accès aux
journaux source.

- **Aide → Aide** (`F1`) : rappel de la prise en main.
- **Aide → À propos** : version et crédits.

---

## Licence

Copyright (C) 2026 morfredus

Ce projet est distribué sous les termes de la **GNU General Public License v3.0**.
Voir le fichier [`LICENSE`](../../LICENSE) pour le texte complet.
