---
id: configuration
title: Configuration et modules
description: Choisir les réglages d’intégrité, de reprise, de flux, de débit, de compression et de découverte.
section: Guides pratiques
order: 60
previous: troubleshooting#choose
next: reference#manager
kind: guide
sourceRevision: 2
---

## Valeurs du gestionnaire {#defaults}

`TransferManager` copie son `TransferConfig` à la construction. Modifier la configuration d’origine ne reconfigure pas les gestionnaires existants. Utilisez l’API de session pour changer le débit d’un transfert.

| Réglage | Valeur par défaut et rôle |
| --- | --- |
| `hasherFactory` | Vide dans un simple `TransferConfig` ; obligatoire. La fabrique globale ajoute BLAKE3 s’il est lié. |
| `compressor`, `compression` | Aucun compresseur dans la configuration simple ; mode `Auto`. Les pairs doivent négocier le même format. |
| `localName` | Libellé d’affichage vide, sans authentification. |
| `maxParallelStreams`, `maxParallelStreamsWan` | 4 flux en LAN/Loopback et 2 en WAN ; bornés à 1–16 et à la limite LAN. |
| `maxBandwidthBytesPerSec` | 0, sans plafond demandé. |
| `relayedMaxBandwidthBytesPerSec` | 1 Mio/s, en plus des limites de session. |
| `defaultDownloadDirectory` | Vide ; renseignez-le ou passez un dossier à `accept()`. |
| `conflictPolicy` | `Rename`, préservant les fichiers existants différents. |
| `verifyFilesAfterTransfer` | `true` ; relire et vérifier chaque fichier terminé. |
| `verifyPartialDataOnResume` | `true` ; vérifier les blocs annoncés par l’état sauvegardé. |
| `skipIdenticalExistingFiles` | `true` ; réutiliser les fichiers finalisés correspondant au manifeste. |
| `keepPartialFilesOnCancel` | `false` ; les échecs conservent néanmoins les partiels. |
| `offerTimeout` | 0 ; attendre indéfiniment la réponse de l’application. |
| `stateSaveInterval` | 1000 ms, plus une sauvegarde à l’arrêt de la session. |
| `receiveBufferBytes` | 4 Mio de charge utile en attente par flux reçu. |
| `maxManifestBytes` | 256 Mio ; refuser les manifestes annoncés plus grands. |
| `followSymlinks` | `false` ; ignorer les liens symboliques dans les sources. |
| `progressInterval` | 100 ms entre notifications ; 0 signale chaque bloc. |

## Politique du lien et compression {#policy}

L’émetteur actualise sa politique deux fois par seconde depuis les `LinkMetrics`. Un lien sur relais utilise un seul flux et le plus bas des plafonds applicables. Une perte de paquets supérieure à 5 %, ou une bande passante estimée inférieure à 8 Mbit/s, ramène aussi le parallélisme à un flux.

En `CompressionMode::Auto`, Loopback contourne la compression, un LAN direct utilise un effort rapide, les liens WAN direct/client-serveur un effort équilibré et les relais un effort élevé. Les modes explicites sont `Off`, `Fast`, `Balanced` et `High`. CyPSend Zstd envoie un bloc brut si la compression économise moins de 5 %, et adapte ses essais pour le contenu peu compressible.

`CYPSEND_USE_SYSTEM_BLAKE3` et `CYPSEND_USE_SYSTEM_ZSTD` choisissent des bibliothèques installées plutôt que les sources embarquées. `CYPSEND_BLAKE3_SIMD=OFF` sélectionne la compilation portable de BLAKE3. Consultez l’[index des licences](doc:licenses#components) avant de distribuer les archives liées statiquement.

## Découverte LAN {#discovery}

Liez `CyPSend::LanDiscovery` et incluez `<CyPSend/LanDiscovery/MdnsDiscovery.hpp>`. Remplissez `LocalPeerInfo` avec l’identifiant non nul du backend de transport, un nom UTF-8 et son port d’écoute. `MdnsDiscovery::start(self, callbacks)` indique si la découverte a démarré ; consultez `peers()` ou traitez `onPeerFound` et `onPeerLost`. `refresh()` demande une interrogation immédiate et `stop()` retire l’annonce.

Le service est `_cypsend._tcp.local.`. La découverte annonce les interfaces IPv4 et possède un thread. Les valeurs par défaut sont une interrogation toutes les 5 secondes, un délai de perte du pair de 30 secondes et un TTL de 120 secondes. Les pare-feu doivent autoriser le multicast mDNS ; sous Android, l’application doit aussi détenir un `WifiManager.MulticastLock`. Les adresses et identifiants annoncés ne sont pas fiables avant l’authentification du pair par votre transport.
