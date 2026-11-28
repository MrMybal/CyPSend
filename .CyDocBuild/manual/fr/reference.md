---
id: reference
title: API publique et protocole
description: Retrouver les points d’entrée, contrats d’extension et messages du transfert.
section: Référence
order: 70
previous: configuration#defaults
next: licenses#license
kind: api
sourceRevision: 2
---

## Gestionnaire de transferts {#manager}

Incluez `<CyPSend/TransferManager.hpp>` ou l’en-tête global `<CyPSend/CyPSend.hpp>`. Les déclarations CyPSend utilisent `cypsend` ; celles du transport utilisent `cytransport`.

| Opération | Paramètres et résultat |
| --- | --- |
| `TransferManager(config)` | Copie la configuration et possède les threads de ses sessions. |
| `attach(backend)` | Enregistre le protocole et retourne un `cytransport::Status`. |
| `detach(backend)` | N’accepte plus les offres de ce backend ; les transferts en cours continuent. |
| `setOnIncomingOffer(handler)` | Remplace le gestionnaire de décision des offres entrantes. |
| `send(session, path)` | Propose un fichier ou dossier ; retourne une `shared_ptr<SendSession>`. |
| `send(session, SendRequest)` | Propose une liste de chemins avec un nom d’affichage optionnel. |
| `activeSessions()` | Retourne les sessions non terminées dans l’ordre de création. |
| `config()` | Retourne la configuration par référence constante. |
| `shutdown()` | Détache les backends, arrête les threads et attend leur fin. |

## Sessions {#sessions}

`<CyPSend/TransferSession.hpp>` déclare `TransferSession`, `SendSession`, `ReceiveSession` et `SessionCallbacks`. Les accesseurs communs sont `id()`, `direction()`, `remotePeerId()`, `offer()`, `manifest()`, `state()`, `error()`, `errorMessage()` et `progress()`. Le manifeste peut être nul avant sa transmission pendant la négociation.

Utilisez `setCallbacks(callbacks)`, `pause()`, `resume()`, `cancel()`, `setMaxBandwidthBytesPerSec(bytesPerSecond)` et `maxBandwidthBytesPerSec()` pour les contrôles. `waitUntilFinished(timeout)` retourne vrai lorsque la session atteint un état final. `SendSession::sources()` donne les chemins sources demandés. Une session reçue ajoute `accept(destination = {})`, `reject(reason = {})`, `destinationDirectory()` et `receivedFiles()`.

`<CyPSend/Types.hpp>` fournit `TransferOffer`, `ProgressSnapshot`, `TransferId`, `Hash256`, `TransferDirection`, `TransferState` et `TransferError`. `isFinished(state)` identifie `Completed`, `Cancelled` et `Failed` ; `toString(state)` et `toString(error)` fournissent des libellés de diagnostic stables. Consultez le [sens des états finaux](doc:recovery#confirmation).

## Intégrité, inventaire et extensions {#extensions}

`<CyPSend/Manifest.hpp>` décrit `Manifest`, `ManifestEntry` et `BlockLocation`. `chooseBlockSize(fileSize)` choisit 64 Kio sous 8 Mio, 512 Kio sous 256 Mio, 1 Mio sous 2 Gio et 2 Mio au-delà. `blockCountFor(fileSize, blockSize)` arrondit au supérieur ; les fichiers vides n’ont aucun bloc. `locateBlock(manifest, blockIndex)` attend un indice global valide. Les chemins sont relatifs, en UTF-8 avec séparateurs `/`.

`<CyPSend/IHasher.hpp>` définit `algorithm()`, `reset()`, `update(bytes)` et `finalize()`. La fabrique doit accepter des appels concurrents ; chaque instance est utilisée par un seul thread de travail à la fois. `hashBytes(hasher, bytes)` réinitialise puis hache un tampon complet. Les pairs doivent annoncer le même nom d’algorithme.

`<CyPSend/ICompressor.hpp>` définit `name()`, `compress(input, output, effort)` et `decompress(input, rawSize, output)`. Un compresseur est partagé entre sessions et doit accepter les appels concurrents. Un résultat de compression faux demande l’envoi brut ; la décompression doit refuser les entrées malformées et produire exactement `rawSize` octets sans dépasser cette taille.

`<CyPSend/Bitfield.hpp>` expose la carte de présence des blocs. `<CyPSend/TokenBucket.hpp>` fournit une limitation en octets avec `setRate`, `available`, `take`, `refund` et `timeUntilAvailable` ; passez des instants monotones et utilisez chaque seau depuis un seul thread. `<CyPSend/TransferConfig.hpp>` expose `computeLinkPolicy(metrics, config, sessionLimit)` et les types de configuration.

Les en-têtes optionnels sont `<CyPSend/Blake3/Blake3Hasher.hpp>`, `<CyPSend/Zstd/ZstdCompressor.hpp>` et `<CyPSend/LanDiscovery/MdnsDiscovery.hpp>`. La découverte implémente `<CyPSend/IPeerDiscovery.hpp>` avec `start`, `stop`, `isRunning`, `peers` et `refresh`.

## Séquence du protocole {#protocol}

Le protocole `cypsend/1.0` utilise un flux de contrôle et plusieurs flux de données en arrière-plan. Chaque flux commence par `Hello`, qui donne son rôle et son identifiant de transfert. Une trame contient un octet de type, une longueur de charge utile 32 bits little-endian et sa charge utile.

1. L’émetteur envoie `Hello` et `Offer`.
2. Le récepteur retourne `OfferReply`, avec son consentement et le compresseur négocié.
3. L’émetteur transmet des `ManifestPart` ; le récepteur vérifie l’empreinte du manifeste annoncée dans l’offre.
4. Le récepteur retourne `ResumeBitfield` pour indiquer le contenu vérifié déjà présent.
5. Les flux de données portent `Hello` et `Block` ; `BlockNack` demande de renvoyer un bloc invalide.
6. Le récepteur envoie `Complete` lorsque les fichiers sont finalisés.

```diagram
{"type":"sequence","title":"Transfert réussi : de l’offre à la confirmation finale","description":"Ce parcours montre une offre acceptée ; un refus termine la négociation avant tout envoi de contenu. Le consentement précède le manifeste et les blocs de données. Le récepteur n’envoie Complete qu’après finalisation de tous les fichiers. L’émetteur attend ce message pour annoncer le succès ; une coupure peut empêcher sa réception.","actors":[{"id":"sender","label":"Émetteur / CyPSend"},{"id":"receiver","label":"Récepteur / CyPSend"}],"messages":[{"from":"sender","to":"receiver","label":"Hello + Offer"},{"from":"receiver","to":"sender","label":"OfferReply : accord","reply":true},{"from":"sender","to":"receiver","label":"ManifestPart"},{"from":"receiver","to":"sender","label":"ResumeBitfield","reply":true},{"from":"sender","to":"receiver","label":"Block : contenu manquant"},{"from":"receiver","to":"sender","label":"Complete : fichiers finalisés","reply":true}]}
```

`Pause`, `Resume`, `RateLimit` et `Abort` circulent sur le flux de contrôle. Une version majeure incompatible est refusée. `CompletionUnconfirmed` est un résultat local ; le code de déconnexion existant reste utilisé sur le réseau. La fiabilité du transport ne garantit pas l’arrivée de la confirmation finale après une coupure de connexion.
