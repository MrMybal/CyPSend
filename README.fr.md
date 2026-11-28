<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/fr/overview">Manuel hors ligne</a><br>
      <a href="https://github.com/MrMybal/CyPSend">Dépôt</a><br>
      <a href="include/CyPSend/CyPSend.hpp">En-têtes publics</a><br>
      <a href="examples/cypsend_demo.cpp">Exemple</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyPSend</strong><br><sub>Transfert de fichiers C++20</sub></td>
    <td width="300" align="right" valign="top">
      <p><sub>Licence de la bibliothèque</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.fr.md"><strong>0.1.0</strong></a><br><strong>EN DÉVELOPPEMENT</strong></p>
    </td>
  </tr>
</table>

<h1 align="center">CyPSend</h1>

Une bibliothèque C++20 qui envoie fichiers et dossiers d’un pair à un autre, pour les développeurs qui construisent des outils de transfert sur l’écosystème CyLink. L’application fournit un backend CyTransport pour les connexions LAN, WAN direct ou sur relais.

> **EN DÉVELOPPEMENT · 0.1.0**
>
> Disponible sous forme de sources. L’API et le protocole peuvent changer entre deux versions mineures. Lisez les [notes de version et limites connues](VERSION.fr.md) avant de l’intégrer.

## À propos de CyPSend

Proposez un fichier ou un dossier à un pair, laissez son utilisateur accepter ou refuser, puis transférez le contenu bloc par bloc, chaque bloc étant vérifié. Un transfert interrompu reprend là où il s'est arrêté ; un transfert sur relais se bride de lui-même.

CyPSend n’a pas d’interface graphique. Le moteur de transfert est écrit contre `cytransport::IPeerSession` et `cytransport::IStream` : l’application choisit le backend réseau, l’interface et la destination des fichiers. Le module optionnel mDNS ouvre des sockets de découverte. BLAKE3, Zstandard et mDNS restent derrière des classes PIMPL : aucun en-tête tiers n’atteint l’API publique.

## Fonctionnalités

- **Consentement d'abord :** l'émetteur fait une offre (nom, nombre de fichiers, taille, identité authentifiée de l'émetteur) ; le récepteur accepte, refuse ou choisit la destination, immédiatement ou plus tard depuis n'importe quel thread.
- **Blocs et manifeste :** les fichiers sont découpés en blocs de 64 Kio à 2 Mio selon leur taille. Le manifeste contient l'empreinte BLAKE3 de chaque bloc et de chaque fichier ; rien n'atteint le disque sans vérification.
- **Reprise par Bitfield :** chaque fichier est écrit dans un `.cypsend.part` accompagné d'un `.cypsend.state`. Après une interruption, le récepteur renvoie le Bitfield des blocs qu'il détient et l'émetteur n'envoie que les autres. Les fichiers identiques déjà en place sont ignorés.
- **Flux parallèles :** les blocs sont répartis sur N `IStream` de priorité `Background` ; les messages de contrôle ont leur propre flux.
- **Contre-pression :** `BufferFull` et `onWritable` en émission, `setReadEnabled` en réception. La mémoire utilisée est d'un bloc par flux côté émetteur et d'un tampon borné par flux côté récepteur, quelle que soit la taille des fichiers.
- **Adaptation au lien :** les `LinkMetrics` sont lues deux fois par seconde. Un lien `Relayed` reçoit un seul flux et un plafond de débit configurable ; un lien lent ou à pertes perd ses flux parallèles.
- **Contrôle et progression :** `pause()`, `resume()`, `cancel()`, `setMaxBandwidthBytesPerSec()` (token bucket) des deux côtés ; `ProgressSnapshot` thread-safe avec octets, vitesse instantanée et moyenne, temps restant, fichier en cours et état.
- **Modules optionnels :** compression Zstandard adaptative qui contourne les données gagnant moins de 5 %, et découverte mDNS des pairs du réseau local.

---

## Installation

Clonez ou téléchargez les sources. Ouvrez localement `Documentation/Documentation.html` pour consulter le manuel anglais/français complet ; gardez son dossier `DocData/` à côté. La lecture ne nécessite ni serveur ni Node.js.

Commencez par [votre premier transfert local](Documentation/Documentation.html#/fr/quickstart/goal), puis [intégrez l’envoi et la réception](Documentation/Documentation.html#/fr/transfers/receive). Chaque étape du tutoriel explique le résultat attendu et les vérifications à effectuer en cas d’échec. Pour un problème existant, suivez le [guide de dépannage par symptôme](Documentation/Documentation.html#/fr/troubleshooting/choose).

CyPSend requiert CMake 3.24+, un compilateur C++20 et CyTransport 0.1. Les deux étant installés dans le même préfixe, ajoutez ceci au `CMakeLists.txt` de votre application :

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyTransferApp LANGUAGES CXX)

find_package(CyPSend 0.1 CONFIG REQUIRED)
add_executable(MyTransferApp main.cpp)
target_link_libraries(MyTransferApp PRIVATE CyPSend::CyPSend)
```

Passez le préfixe d'installation par `CMAKE_PREFIX_PATH`. `CyPSend::CyPSend` lie tous les modules compilés ; vous pouvez aussi ne lier que le nécessaire :

| Cible CMake | Contenu | Dépend de |
| --- | --- | --- |
| `CyPSend::Core` | Moteur : manifeste, protocole par blocs, reprise, limite de débit, multi-flux ; `IHasher`, `ICompressor`, `IPeerDiscovery` | `CyTransport::CyTransport`, threads |
| `CyPSend::Blake3` | `Blake3Hasher`, le `IHasher` du protocole | `CyPSend::Core`, BLAKE3 embarqué |
| `CyPSend::Zstd` | `ZstdCompressor`, compression adaptative par bloc | `CyPSend::Core`, zstd embarqué |
| `CyPSend::LanDiscovery` | `MdnsDiscovery`, pairs du réseau local | `CyPSend::Core`, mdns embarqué |
| `CyPSend::CyPSend` | Tout ce qui précède et a été compilé | |

## Utilisation

```cpp
#include <CyPSend/CyPSend.hpp>

using namespace cypsend;

TransferConfig config = makeDefaultTransferConfig();   // BLAKE3, et zstd s'il est lié
config.localName = "Portable du salon";
config.defaultDownloadDirectory = "downloads";
TransferManager manager(config);

// Réception : l'application décide pour chaque offre.
manager.setOnIncomingOffer([](const TransferOffer &offer, const std::shared_ptr<ReceiveSession> &session) {
    // offer.name, offer.fileCount, offer.totalBytes, offer.senderFingerprint ...
    session->accept();                                  // ou accept(dossier), ou reject("raison")
});
manager.attach(backend);                                // enregistre "cypsend/1.0" sur un ITransportBackend

// Envoi : n'importe quelle cytransport::IPeerSession convient.
std::shared_ptr<SendSession> sending = manager.send(peerSession, "photos");
sending->setMaxBandwidthBytesPerSec(8 * 1024 * 1024);

const ProgressSnapshot progress = sending->progress();  // depuis n'importe quel thread
// progress.fraction(), progress.instantSpeedMBps, progress.estimatedTimeRemaining, progress.state
```

`sending->pause()`, `resume()` et `cancel()` fonctionnent de la même façon sur une `ReceiveSession`. Pour reprendre après une coupure, renvoyez les mêmes sources vers la même destination : le récepteur retrouve ses fichiers partiels. [`examples/cypsend_demo.cpp`](examples/cypsend_demo.cpp) est un programme complet bâti sur ces appels.

## Sources, compilation et bibliothèques requises

Fournissez un checkout de CyTransport, ou installez-le d'abord. Cet exemple utilise des dossiers voisins :

```sh
git clone https://github.com/MrMybal/CyTransport.git
git clone https://github.com/MrMybal/CyPSend.git
cd CyPSend
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DCYPSEND_WITH_ZSTD=ON -DCYPSEND_WITH_MDNS=ON
cmake --build build/release --config Release
cmake --install build/release --config Release --prefix build/install
```

La configuration ne télécharge jamais rien : BLAKE3, zstd et mdns sont embarqués dans `third_party/` à des révisions figées. Les bibliothèques sont statiques. `cmake --preset dev` compile tous les modules avec les tests et `ctest --preset dev` les exécute ; le preset `android-arm64` attend `ANDROID_NDK_HOME` et Ninja.

| Option CMake | Défaut | Rôle |
| --- | --- | --- |
| `CYPSEND_CYTRANSPORT_SOURCE_DIR` | `../CyTransport` à côté des sources | Sources de CyTransport ; si elles sont absentes, un paquet installé est utilisé |
| `CYPSEND_WITH_BLAKE3` | ON | Compile `CyPSend::Blake3` |
| `CYPSEND_WITH_ZSTD` | OFF | Compile `CyPSend::Zstd` |
| `CYPSEND_WITH_MDNS` | OFF | Compile `CyPSend::LanDiscovery` |
| `CYPSEND_BLAKE3_SIMD` | ON | Compile les noyaux SSE2, SSE4.1, AVX2, AVX-512 et NEON, choisis à l'exécution |
| `CYPSEND_USE_SYSTEM_BLAKE3`, `CYPSEND_USE_SYSTEM_ZSTD` | OFF | Lie une bibliothèque installée au lieu des sources embarquées |
| `CYPSEND_BUILD_TESTS`, `CYPSEND_BUILD_EXAMPLES`, `CYPSEND_INSTALL` | ON si projet racine | Tests, `cypsend_demo`, règles d'installation et de paquet |
| `CYPSEND_WARNINGS_AS_ERRORS` | OFF | Fait échouer la compilation sur un avertissement |

| Plateforme | Prérequis de compilation et disponibilité |
| --- | --- |
| Windows x64 | Visual Studio 2022 / MSVC et CMake 3.24+ ; compilation depuis les sources. |
| Linux x64 | GCC 13 ou Clang 18, CMake 3.24+ et un outil tel que Ninja ; compilation depuis les sources. |
| Android | NDK, Ninja et preset `android-arm64` ; déploiement sur appareil restant à valider. |
| macOS | Cible prévue ; intégration restant à valider. |

## Protocole `cypsend/1.0`

Chaque flux transporte des trames : un octet de type, une longueur 32 bits little-endian, la charge utile. Un transfert utilise un flux de contrôle et N flux de données ; chacun commence par un `Hello` qui nomme le transfert.

```
émetteur                                         récepteur
  Hello, Offer ───────────────── contrôle ─────────►  IncomingOfferHandler
  ◄──────────────────────────────────────────────── OfferReply   accepte / refuse, compresseur
  ManifestPart ... ──────────────────────────────►  vérifié contre l'empreinte de l'offre
  ◄──────────────────────────────────────────────── ResumeBitfield   blocs déjà détenus
  Hello, Block ... ───────────── données × N ────►  empreinte, écriture, sauvegarde d'état
  ◄──────────────────────────────────────────────── BlockNack   un bloc à renvoyer
  ◄──────────────────────────────────────────────── Complete   tous les fichiers vérifiés, en place
```

`Pause`, `Resume`, `RateLimit` et `Abort` circulent sur le flux de contrôle à tout moment. L'empreinte du manifeste identifie le contenu : un transfert repris est reconnu bien que son identifiant soit nouveau ; un fichier d'état est lié à l'empreinte de son fichier, donc un partiel laissé par une autre version du fichier est écarté. Un récepteur refuse un manifeste contenant un chemin absolu, un composant `..` ou un chemin qui sort du dossier de destination. [`src/Core/Messages.hpp`](src/Core/Messages.hpp) documente chaque message.

## Limites de la 0.1.0

- Aucun backend réseau n'est fourni ici : les tests et l'exemple tournent sur `CyTransport::Loopback`.
- Un thread de travail par session effectue les E/S fichiers, le hachage et la compression de cette session.
- Un émetteur lit ses sources une fois pour les hacher avant l'offre, puis une seconde fois pour les envoyer. Une source modifiée entre-temps fait échouer le transfert avec `SourceChanged` ou `IntegrityError`.
- La progression de l'émetteur compte les blocs remis au transport ; celle du récepteur compte les blocs vérifiés sur disque.
- Si la connexion tombe après l'envoi de tous les blocs mais avant l'arrivée de `Complete`, l'émetteur termine en `Failed` avec `CompletionUnconfirmed` : le récepteur peut déjà être `Completed`. Une nouvelle tentative avec le même contenu vérifie la destination et, si la réutilisation des fichiers identiques est activée, ne renvoie pas ceux qui y sont déjà vérifiés.
- Les dates de modification sont restaurées. Les permissions, attributs étendus et liens symboliques ne sont pas transférés.
- `MdnsDiscovery` est IPv4 uniquement. Elle indique où se trouve un pair ; c'est le backend de transport qui prouve qui il est.
- Les objets BLAKE3 et zstd embarqués font partie des archives. Une application qui lie sa propre copie doit compiler CyPSend avec `CYPSEND_USE_SYSTEM_BLAKE3` ou `CYPSEND_USE_SYSTEM_ZSTD`.

---

## Licence

CyPSend est sous [licence MIT](LICENSE). Chaque dépendance est sous licence permissive et conserve ses propres termes ; gardez les notices complètes lorsque vous distribuez du code lié. Le [manifeste de provenance](third_party/manifest.json) liste chaque fichier embarqué avec sa révision amont et son SHA-256.

| Bibliothèque · source | Licence · termes | Usage / périmètre |
| --- | --- | --- |
| CyTransport | MIT | Contrat de transport séparé ; requis par tous les modules. |
| [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) 1.8.7 | [CC0-1.0 OR Apache-2.0](third_party/licenses/blake3.txt) | Hachage privé des blocs et des fichiers de `CyPSend::Blake3` ; utilisé sous CC0-1.0. |
| [zstd](https://github.com/facebook/zstd) 1.5.7 | [BSD-3-Clause](third_party/licenses/zstd.txt) | Compression privée par bloc de `CyPSend::Zstd` ; alternative BSD de la double licence. |
| [mdns](https://github.com/mjansson/mdns) 1.4.3 | [Unlicense](third_party/licenses/mdns.txt) | Traitement privé des paquets mDNS/DNS-SD de `CyPSend::LanDiscovery`. |
| [CyDoc](https://github.com/MrMybal/CyDoc) 0.2.0 | [MIT](Documentation/DocData/assets/notices/CyDoc-MIT.txt) | Lecteur du manuel hors ligne ; distinct du moteur C++ de transfert. |
| [marked](https://github.com/markedjs/marked), [PrismJS](https://github.com/PrismJS/prism), [esbuild](https://github.com/evanw/esbuild) | [MIT](Documentation/DocData/assets/notices/marked-MIT.txt), [MIT](Documentation/DocData/assets/notices/PrismJS-MIT.txt), [MIT](Documentation/DocData/assets/notices/esbuild-MIT.txt) | Génération de la documentation uniquement ; versions exactes figées dans le fichier de verrouillage de l’outillage. |

## Références et liens

- [Manuel hors ligne](Documentation/Documentation.html#/fr/overview) — ouvrir localement le lecteur téléchargé
- [Tutoriel du premier transfert](Documentation/Documentation.html#/fr/quickstart/goal) et [dépannage](Documentation/Documentation.html#/fr/troubleshooting/choose)
- [Notes de version](VERSION.fr.md) et [suivi des problèmes](https://github.com/MrMybal/CyPSend/issues)
- [Dépôt des sources](https://github.com/MrMybal/CyPSend)
- [En-têtes publics](include/CyPSend) — chaque classe et méthode est documentée sur place
- [Protocole binaire](src/Core/Messages.hpp) et [format du manifeste](src/Core/ManifestCodec.hpp)
- [Exemple](examples/cypsend_demo.cpp) et [tests](tests)
- [Provenance des dépendances](third_party/manifest.json)
