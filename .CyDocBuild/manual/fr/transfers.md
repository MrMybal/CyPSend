---
id: transfers
title: Envoyer et recevoir
description: Accepter les offres, envoyer du contenu, afficher la progression et arrêter proprement.
section: Guides pratiques
order: 30
previous: quickstart#next
next: recovery#confirmation
kind: guide
sourceRevision: 2
---

## Préparer la réception {#receive}

Ce guide suppose que la bibliothèque est liée et que votre backend de transport est disponible. Pour commencer par un exemple complet exécutable, utilisez le [tutoriel de transfert local](doc:quickstart#goal).

Créez un gestionnaire depuis une configuration. `makeDefaultTransferConfig()` installe la fabrique BLAKE3 lorsque son module est lié, ainsi que le compresseur Zstandard s’il est disponible. Avec le cœur seul, fournissez votre propre `hasherFactory`.

```cpp
#include <CyPSend/CyPSend.hpp>

cypsend::TransferConfig config = cypsend::makeDefaultTransferConfig();
config.localName = "Appareil de réception";
config.defaultDownloadDirectory = "downloads";
cypsend::TransferManager manager(config);

manager.setOnIncomingOffer([](const cypsend::TransferOffer& offer,
                             const std::shared_ptr<cypsend::ReceiveSession>& session) {
    session->accept();
});
```

Appelez `manager.attach(backend)` avec le `ITransportBackend` de votre application et vérifiez le `cytransport::Status` retourné. Cela enregistre `cypsend/1.0`. Configurez l’écoute du backend par sa propre API. L’extrait accepte automatiquement ; une application interactive devrait présenter l’offre, conserver la session, puis appeler `accept(destination)` ou `reject(reason)` après la décision de l’utilisateur. Sans gestionnaire d’offre, les offres entrantes sont refusées.

**Résultat attendu :** le gestionnaire reçoit l’offre et son acceptation fait quitter la négociation à la session. Si aucune offre n’apparaît, suivez [les vérifications du récepteur](doc:troubleshooting#offer).

`localName` est un libellé d’affichage, pas une identité authentifiée. Utilisez `senderFingerprint`, authentifié par le transport, comme identité du pair et appliquez la politique de confiance de votre application avant d’accepter.

## Envoyer un fichier ou dossier {#send}

Obtenez une `std::shared_ptr<cytransport::IPeerSession>` connectée depuis votre backend. Puis :

```cpp
auto sending = manager.send(peerSession, std::filesystem::path("photos"));
sending->setMaxBandwidthBytesPerSec(8 * 1024 * 1024);
```

Un dossier conserve son nom à destination. Pour plusieurs sources, remplissez `SendRequest::paths` et éventuellement `SendRequest::name` ; leurs noms de base doivent être distincts. `send()` retourne toujours une session, y compris pour une demande qui échoue immédiatement. Consultez son état et son erreur plutôt que tester si le pointeur est nul.

**Résultat attendu :** après acceptation, les blocs vérifiés progressent jusqu’à un état final. `Completed` côté émetteur signifie que le récepteur a confirmé la finalisation ; [une confirmation finale manquante](doc:recovery#confirmation) constitue un résultat distinct.

## Progression et contrôles {#progress}

Interrogez `session->progress()` pour obtenir un `ProgressSnapshot` cohérent, ou installez des `SessionCallbacks`. L’instantané comprend état, erreur, totaux d’octets et de blocs, quantités reprises, charge utile transmise, compteurs de fichiers, vitesse et temps restant estimé. Les champs de vitesse nommés `MBps` utilisent des mébioctets par seconde.

La progression de l’émetteur compte les blocs remis au transport ; celle du récepteur compte les blocs vérifiés écrits sur disque. Atteindre 100 % côté émetteur ne constitue pas une confirmation finale. Consultez les [états de fin](doc:recovery#confirmation).

`pause()`, `resume()`, `cancel()` et `setMaxBandwidthBytesPerSec()` fonctionnent des deux côtés. Les blocs déjà en file peuvent encore être traités après une pause. Une limite de débit nulle supprime le plafond demandé ; la politique de relais peut conserver son propre plafond.

## Threads et durée de vie {#lifetime}

Les callbacks s’exécutent sur le thread de travail de la session : gardez-les courts, non bloquants et sans exception ; transmettez les mises à jour graphiques au thread de l’interface. Installer des callbacks ne rejoue pas un état déjà terminé ; consultez `state()` après leur installation. `waitUntilFinished(timeout)` attend la fin, pas nécessairement le succès, et ne doit pas être appelé depuis les callbacks de cette session.

Appelez `manager.shutdown()` depuis le code applicatif avant d’arrêter ses backends de transport. L’arrêt attend les threads de travail et conserve les fichiers partiels réutilisables. Ne l’appelez pas depuis un callback de session ou d’offre. Les sessions restent consultables après la destruction de leur gestionnaire.
