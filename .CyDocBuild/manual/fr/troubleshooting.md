---
id: troubleshooting
title: Diagnostiquer un problème de transfert
description: Partir d’un symptôme, vérifier sa cause et reconnaître une reprise réussie.
section: Guides pratiques
parent: transfers
order: 50
previous: recovery#errors
next: configuration#defaults
kind: guide
sourceRevision: 1
---

## Choisir le symptôme {#choose}

Consultez les valeurs finales de `state()`, `error()` et `errorMessage()` sur la session concernée. `waitUntilFinished()` signifie que la tentative s’est arrêtée, pas qu’elle a réussi. Commencez par le symptôme correspondant ci-dessous.

| Symptôme | Point de départ |
| --- | --- |
| La configuration ou la recherche de paquet échoue | [Retrouver la dépendance](doc:troubleshooting#build). |
| Aucune offre entrante n’apparaît | [Vérifier le récepteur](doc:troubleshooting#offer). |
| Émetteur et récepteur ne terminent pas de la même façon | [Réconcilier la confirmation](doc:troubleshooting#confirmation). |
| Une nouvelle tentative renvoie tout le fichier | [Vérifier le contenu réutilisable](doc:troubleshooting#resume). |
| Un pair manque dans la découverte | [Vérifier mDNS séparément](doc:troubleshooting#discovery). |
| Le manuel est vide ou un lien d’aide échoue | [Vérifier le dossier exporté et la route](doc:troubleshooting#manual). |

## CMake ne trouve pas CyTransport ou CyPSend {#build}

Déterminez si vous compilez la bibliothèque ou consommez un paquet installé. Pour une compilation source, placez CyTransport à côté de CyPSend ou renseignez `CYPSEND_CYTRANSPORT_SOURCE_DIR` avec son vrai dossier. Pour un paquet installé, faites pointer `CMAKE_PREFIX_PATH` vers le préfixe d’installation, et non vers un dossier `include`. Compilez et installez la configuration que le projet consommateur doit lier.

**Réussite :** CMake trouve `CyPSend::Core` ou la cible globale et le consommateur se lie correctement. Poursuivez avec [l’installation](doc:installation#consume) si un composant reste indisponible.

## Aucune offre ne parvient au récepteur {#offer}

```steps
{"items":[{"title":"Vérifier la session de transport","body":"Confirmez que votre backend a établi une `IPeerSession` authentifiée vers le pair voulu. La démonstration fournie ne connecte que des pairs dans son propre processus.","result":"La session est connectée à l’identifiant de transport attendu.","troubleshooting":"Une adresse découverte ne suffit pas. Établissez la session avec votre backend avant d’appeler `send()`."},{"title":"Enregistrer la réception et répondre aux offres","body":"Vérifiez le `Status` retourné par `manager.attach(backend)` et installez `setOnIncomingOffer`. Appelez `accept()` ou `reject()` lorsque l’application décide.","result":"Le gestionnaire de décision reçoit une offre et la session quitte la négociation après acceptation.","troubleshooting":"`AlreadyExists` peut indiquer qu’un autre gestionnaire possède ce protocole. Sans gestionnaire d’offre, le refus est automatique ; `offerTimeout` peut arrêter une offre sans réponse."},{"title":"Vérifier la configuration d’intégrité","body":"Utilisez `makeDefaultTransferConfig()` avec la cible BLAKE3 liée, ou fournissez une `hasherFactory` valide des deux côtés.","result":"La session n’échoue plus avec `NoHasher` ou `HashAlgorithmMismatch`.","troubleshooting":"Lier le cœur seul n’installe pas de hasher. Les deux côtés doivent annoncer le même nom d’algorithme."}]}
```

## Le récepteur a terminé, pas l’émetteur {#confirmation}

`Failed / CompletionUnconfirmed` signifie que l’émetteur a remis tous les blocs au transport sans recevoir la confirmation finale avant la coupure. La destination peut déjà être complète. Ne la supprimez pas et ne déclarez pas le succès à partir des seuls 100 % de progression émetteur.

Reconnectez les pairs et proposez le même contenu à la même destination. Laissez `skipIdenticalExistingFiles` activé. **Réussite :** la nouvelle tentative atteint `Completed` et réutilise les fichiers identiques vérifiés. S’il manquait du contenu, seuls les blocs manquants sont envoyés. Consultez [les règles exactes de confirmation](doc:recovery#confirmation).

## Une reprise renvoie du contenu ou laisse des partiels {#resume}

Confirmez que le contenu source et la destination sont inchangés. Conservez ensemble les `.cypsend.part` et `.cypsend.state` correspondants. Une source modifiée, un état absent ou une vérification échouée empêchent leur réutilisation. L’annulation supprime les partiels par défaut ; un échec ordinaire les conserve.

`ConflictPolicy::Rename` peut choisir un autre chemin final si un fichier différent existe déjà à destination. Utilisez `receivedFiles()` pour retrouver les vrais chemins. **Réussite :** les compteurs de reprise reflètent le contenu vérifié réutilisable et les fichiers terminés n’ont plus de nom temporaire.

Pour `IoError`, vérifiez les droits de destination et le stockage disponible. Pour `IntegrityError`, conservez le message exact et recherchez une modification des sources ou de la destination pendant le transfert. Ne désactivez pas la vérification pour masquer l’erreur.

## mDNS ne trouve aucun pair {#discovery}

Vérifiez le booléen retourné par `start()`, l’identifiant non nul et le port d’écoute annoncé. Les pairs doivent partager un réseau transportant le multicast mDNS IPv4, avec des règles de pare-feu adaptées. Sous Android, l’application doit aussi détenir son verrou multicast. La découverte ne crée pas de backend réseau de transfert.

**Réussite :** `onPeerFound` ou `peers()` contient l’identifiant annoncé et l’adresse attendus. Authentifiez cet identifiant par le transport avant d’accepter le contenu. Consultez [les réglages de découverte](doc:configuration#discovery).

## Un manuel local ou un lien d’aide échoue {#manual}

Ouvrez le fichier extrait `Documentation/Documentation.html` avec tout son dossier `DocData/` à côté. Copier le seul HTML d’entrée ne suffit pas. Utilisez le sélecteur de langue et l’arbre pour retrouver le sujet ; Ctrl+K ouvre la recherche et retirer les filtres élargit les résultats.

Une route existante comme `Documentation.html#/en/recovery/confirmation` doit ouvrir la même section après une mise à jour. **Réussite :** le sujet s’affiche, son édition est complète et la section est accessible. Signalez un lien d’aide applicatif défectueux avec sa route exacte ; CyPSend lui-même ne possède ni interface graphique ni raccourci F1.

## Préparer un signalement utile {#report}

Notez la version de la bibliothèque, la direction, l’état final, le code et le message d’erreur, le backend choisi et la présence du problème dans la démonstration locale. Pour une reprise, précisez si source ou destination ont changé. Relisez les chemins et captures avant de les partager ; le contenu des fichiers, les identifiants secrets et les noms personnels ne sont pas nécessaires pour expliquer un code d’erreur.
