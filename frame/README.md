# De zandtafel op het lijstje

De simulatie uit `../index.html` als programma in C, schermvullend op het
scherm van de Pix-Star. Een kogel trekt patronen door het zand, het ene na
het andere: golven, lussen, sterren, facetten, wervels, vlechten en
ijskristallen, elk over wat het vorige achterliet.

`zandtafel.c` volgt het script van de pagina deel voor deel en met dezelfde
namen: de generator (de baan van de kogel), het zand (een hoogtekaart) en het
licht (van hoogte naar kleur, alleen voor het vlak dat veranderde). Het tekent
via DRM/KMS met page flips: de kernel van het lijstje heeft geen `/dev/fb0` en
het systeem geen grafische laag. Gelinkt is het alleen tegen libc en libm.
Staat Mesa op het systeem, dan opent het die zelf (`dlopen`) en belicht de GPU
het zand; anders doet de CPU dat, in twee buffers.

## Bestanden

| Bestand | |
| --- | --- |
| `zandtafel.c` | het programma |
| `Makefile` | bouwt het, voor deze computer of (in Docker) voor het lijstje |
| `deploy.sh` | zet een nieuwe versie op een draaiend lijstje |
| `Dockerfile` | de compiler voor het lijstje: armv7 Alpine, dezelfde musl |
| `check.sh`, `page-check.env` | tekent het programma nog wat de pagina tekent? |
| `ref.js` | draait het script van de pagina onder node, voor die vergelijking |

## Op het lijstje

Het systeem op de SD-kaart komt uit
[vphoto-frame-linux](https://github.com/zarq/vphoto-frame-linux), branch
`pixstar`. Die repository neemt deze als submodule op, bouwt `zandtafel.c`
in het image en start het vroeg in het opstarten als dienst `zandtafel`.
Meldingen gaan naar syslog (`/var/log/messages`).

Op de FAT-partitie van de kaart (`FRAMEBOOT`):

- `zandtafel.conf` zet opties: `ZANDTAFEL_OPTS="--light moon --bak vol"`.
- `zandtafel.off` (een leeg bestand volstaat) laat het scherm aan de console.

### Wat het programma van het lijstje verwacht

Dit is de grens met vphoto-frame-linux: wat hier verandert zonder dat het
lijstje mee hoeft te veranderen, en wat niet.

- Een DRM-apparaat (`/dev/dri/card*`) met een scherm van minstens
  1024 × 768, en geen ander programma dat het scherm vasthoudt.
- Toetsenborden als `/dev/input/event*`; ingeplugde worden elke 2 seconden
  gevonden. Ook de zeven knoppen van het frame (gpio-keys met KEY_OK erbij) en
  zijn bewegingssensor (een gpio-keys-schakelaar, SW_FRONT_PROXIMITY); de
  device tree van vphoto-frame-linux maakt die aan.
- De achtergrondverlichting in `/sys/class/backlight/*`; zonder werken ↑ en ↓
  niet, de rest wel. Liefst met fijne standen: het licht zon zet hem in
  procenten van zijn maximum, en de device tree van vphoto-frame-linux geeft
  er 101.
- Een klok die klopt (NTP), voor het licht zon.
- Het lettertype voor de tekstvakken op `/usr/share/zandtafel/osd.psf`
  (PSF2, nu Terminus vet 16 × 32 uit Alpine); zonder werken de toetsen, maar
  zonder tekst.
- Een schrijfbare `/var/lib/zandtafel/` voor de bewaarde instellingen en de
  geharkte bakken.
- Liefst Mesa: `libgbm.so.1`, `libEGL.so.1` en `libGLESv2.so.2`, met de
  lima-driver voor de Mali-400 van de A33 (`/dev/dri/card1`, naast het scherm
  op `card0`). Zonder belicht de CPU het zand, wat ook gaat, maar trager.
- Esc sluit af met status 0; de dienst ziet dat als gestopt, niet als
  vastgelopen.
- Liefst een watchdog (`--watchdog /dev/watchdog0`): als het programma
  vastloopt, crasht of zijn beeld niet meer op het scherm krijgt, herstart
  die het lijstje. Bewust stoppen (Esc, SIGTERM) zet hem eerst uit.

## Toetsen

Op een USB-toetsenbord. Elke toets laat even onder in beeld zien wat hij
deed.

| Toets | |
| --- | --- |
| Esc | stoppen en het scherm aan de console geven (`rc-service zandtafel start` brengt het terug) |
| ← → | langzamer / sneller, ×1,25 per stap, van 2 tot 60.000 px/s zoals de schuif op de pagina |
| ↑ ↓ | helderder / donkerder, in twaalf stappen van 5 % tot vol; ↓ op het minst zet het scherm uit, ↑ of Esc zet het weer aan. Bij het licht zon: lichter of donkerder dan de zon (zie onder) |
| + − | kogel en groeven groter / kleiner (0,7× tot 2×, met vers zand) |
| spatie | pauze / verder |
| Enter | dit patroon meteen afmaken |
| L | licht: warm, maan, amber, zon |
| B | bak: rond, vol (met vers zand) |
| P | patronen: gemengd, golven, lussen, kaleidoscoop (vanaf het volgende patroon) |
| R | harken: vers zand en een nieuw patroon |
| H, ?, F1 | deze toetsen op het scherm, met de huidige instellingen |

## Knoppen op het frame

De zeven knoppen bovenop het Pix-Star, van links naar rechts:

| Knop | | Toets |
| --- | --- | --- |
| ⌄ ⌃ | donkerder / helderder | ↓ ↑ |
| ‹ › | langzamer / sneller | ← → |
| ↩ terug | opnieuw harken | R |
| ☰ menu | patronen: gemengd, golven, lussen, kaleidoscoop | P |
| OK | licht: warm, maan, amber, zon | L |

Ingedrukt houden herhaalt bij de pijlen, net als op een toetsenbord. Naar
de console gaat alleen met Esc op een toetsenbord.

De bewegingssensor laat het scherm aan. Komt er na vijf minuten zonder
beweging weer iemand langs, dan staan de knoppen twaalf seconden in beeld,
behalve als er al een tekstvak staat.

Wat de toetsen instellen (snelheid, licht, bak, patronen, grootte,
helderheid, en bij het licht zon hoeveel lichter of donkerder dan de zon)
staat in `/var/lib/zandtafel/state` en geldt bij de volgende
start, behalve waar `zandtafel.conf` iets anders zegt. Een uitgezet scherm
wordt niet bewaard.

## Een wijziging uitproberen

```sh
frame/deploy.sh 192.168.3.125
```

Compileert `zandtafel.c` in Docker voor het lijstje, controleert dat het nog
tekent wat de pagina tekent, kopieert het via SSH en herstart de dienst. Er
gaat alleen het programma over; de dienst, het lettertype en de rest komen
met het image. `frame/deploy.sh --build` bouwt en controleert alleen.

Het volgende image neemt niet deze werkkopie, maar de commit die
vphoto-frame-linux als submodule vastlegt. Een wijziging houden gaat zo:

```sh
git push                                     # hier, in kinetic-display
cd ../vphoto-frame-linux
git submodule update --remote kinetic-display
git commit -m "..." kinetic-display          # de nieuwe versie vastleggen
./build.sh rootfs && ./build.sh image full
```

Het programma zegt bij het starten welke versie het is (`git describe`, met
`-dirty` voor niet-vastgelegde wijzigingen); `zandtafel --version` ook.

## Opties

```
zandtafel [--seed N] [--speed PX_PER_S] [--bak rond|vol]
          [--kind gemengd|golven|lussen|kaleidoscoop|ster|facetten|wervels|vlecht|kristal]
          [--light zon|warm|moon|amber] [--plek LAT,LON] [--size 0.7..2]
          [--zand glijden|stempel] [--hoek GRADEN] [--gpu ja|nee]
          [--font FILE.psf] [--state FILE] [--stats SECONDS] [--watchdog DEV]
zandtafel --dump FILE.ppm [--scenes N | --proefbaan] [--ball] [--osd TEXT] [dezelfde opties]
zandtafel [--zon GRADEN | --dagduur MINUTEN] [dezelfde opties]
zandtafel --gpu-test FILE.ppm
zandtafel --version
```

| | |
| --- | --- |
| `--seed N` | de reeks patronen; hetzelfde getal als `#zaad-N` op de pagina geeft dezelfde patronen |
| `--speed` | snelheid van de kogel in pixels per seconde (standaard 30; op de pagina 643) |
| `--bak` | `rond`: een ronde bak in een donkere lijst (standaard); `vol`: zand tot de randen |
| `--kind` | `gemengd` (standaard): alle vormen door elkaar; `golven`, `lussen`; `kaleidoscoop`: alle vijf de hoekige vormen, of één ervan: `ster`, `facetten`, `wervels`, `vlecht`, `kristal` |
| `--light` | `zon` (standaard): het licht volgt de zon, zie onder; of een vast licht: `warm`, `moon` of `amber` |
| `--plek` | waar de zon staat: breedte en lengte in graden noord en oost, zoals `52.10,5.18` (De Bilt, de standaard) |
| `--zon` | de zon staat stil, zoveel graden boven de horizon (onder: negatief): om het licht te bekijken, ook met `--dump` |
| `--dagduur` | een dag duurt zoveel minuten: om het licht een dag te zien doorlopen |
| `--size` | kogel en groeven, 0,7 tot 2: 1 is die van de pagina, 2 (standaard) is op het lijstje gekozen |
| `--zand` | `glijden` (standaard): zand dat opzij gaat en wegglijdt, zie hieronder; `stempel`: het oude model van de pagina |
| `--hoek` | de storthoek van het zand in graden, 10 tot 80 (standaard 30) |
| `--gpu` | `nee`: de CPU belicht het zand, ook als Mesa er is |
| `--gpu-test` | het beeld van de GPU naast dat van de CPU, hoe ver ze uiteenliggen en hoe snel de GPU tekent; `FILE.ppm` krijgt dat van de GPU, `FILE.ppm.cpu.ppm` dat van de CPU |
| `--font`, `--state` | een ander lettertype of een ander bestand voor de bewaarde instellingen |
| `--stats` | zo vaak de beelden per seconde en waar de tijd heen gaat in syslog, in plaats van elke 5 minuten |
| `--watchdog` | de watchdog van het lijstje, zoals `/dev/watchdog0`: het programma zet hem aan zodra het eerste beeld op het scherm staat en voedt hem elke seconde, ook tijdens het harken. Blijft dat uit, dan herstart het lijstje (bij de A33 na 16 seconden). Esc en SIGTERM zetten hem eerst uit; een programma dat niet start, zet hem nooit aan |
| `--dump` | geen scherm: N hele patronen tekenen en het beeld wegschrijven, met `FILE.ppm.h` (de hoogtekaart) |
| `--proefbaan` | bij `--dump`: in plaats van patronen een vaste baan voor de vergelijking met de pagina (zie onder) |
| `--ball`, `--osd` | bij `--dump`: de kogel, of een tekstvak, in het beeld |

De patronen in de [README](../README.md) zijn zo gemaakt, en dus na te maken:

```sh
make
./zandtafel --dump vlecht.ppm --seed 3 --scenes 8 --ball
./zandtafel --dump vol.ppm --seed 7 --scenes 3 --bak vol --ball
```

## Het zand

Standaard (`--zand glijden`) drukt de kogel zijn ronde onderkant in een
hoogtekaart van floats, één per pixel. Het zand dat hij wegdrukt komt voor
hem en naast hem terecht; er gaat niets verloren. Wat daarna steiler staat
dan de storthoek (`--hoek`, standaard 30°) glijdt naar beneden, en van de
kammen kruipt wat zand af, zodat die rond worden in plaats van scherp. Kruist
de kogel een oudere groef, dan duwt hij de kammen daarvan opzij en valt er
zand in. 45° gaf op het lijstje te hoge, te steile kammen en 25° was al goed;
30° is gekozen, en steiler hoeft niet. De pagina doet hetzelfde (de keuze
"Zand").

`--zand stempel` is het oude model: onder de kogel een vast profiel, ernaast
een vaste kam, één byte per pixel, en wat hij wegdrukt verdwijnt.

Een vers geharkte bak begint altijd met hetzelfde patroon, per bak, soort
patroon en grootte. Dat uitrekenen kost op het lijstje zo'n 9 seconden, dus
het programma bewaart de bak in `/var/lib/zandtafel/geharkt-*.zand` (3 MB) en
laadt hem daarna in 0,04 s. In de naam zit een hash van alles waarmee de bak
gemaakt is: een andere hoek of grootte geeft een nieuw bestand.

## Licht dat de zon volgt

Met `--light zon` volgt het licht de stand van de zon op de plek van het
lijstje (`--plek`). Het programma rekent die uit met de klok, die het
lijstje met NTP gelijk zet (de korte sommen van de USNO, op een tiende graad;
is de klok niet gezet, dan is het dag). Elke halve minuut kijkt het of het
licht veranderd is.

| Zon | Licht | Achtergrondverlichting |
| --- | --- | --- |
| 8° of meer onder de horizon | zwak roodoranje, 1800 K, een kwart van de sterkte | 5 % |
| 12° of meer erboven | helder wit, 6500 K | vol |

Daartussen gaat het langs een halve cosinus: de kleurtemperatuur in mired
(een miljoen gedeeld door de kelvins, waar gelijke stappen er gelijk
uitzien), de sterkte in lineair licht en de achtergrondverlichting in
gelijke verhoudingen. De kleur van het licht is die van een zwart lichaam,
over de kleur van het zand onder wit licht; de kogel staat in hetzelfde
licht. In De Bilt is het op 24 december van 11:10 tot 14:09 helder wit
en vanaf 17:27 nacht; op 21 juni van 06:58 tot 20:25, en nacht van 23:16
tot 04:08.

↑ en ↓ maken het dan een stap lichter of donkerder dan de zon, en dat
blijft zo. Overdag gaat het niet boven vol, 's nachts niet onder 5 %;
wie overdag tot vol gaat of 's nachts tot 5 %, volgt de zon weer precies.
Een achtergrondverlichting van 1 % was op het lijstje te donker. De device
tree van het lijstje geeft daarvoor 101 standen in plaats van 11: met
stappen van 10 % zou de schemering verspringen.

## Licht en de GPU

Het licht valt van linksboven, met een aandeel vanaf de rand (de ledring).
Het zand heeft een korrel, een tegel van 512 × 512 die naadloos herhaalt; in
de holtes is het iets donkerder, en hier en daar licht een korrel zacht op
waar een helling naar het licht kijkt. De kogel is van staal: hij krijgt de
kleur van het licht en spiegelt naar zijn rand toe het zand.

Met Mesa rekent de CPU per pixel alleen de helling en hoe hol het zand ligt,
voor het stukje dat veranderde; dat gaat als textuur naar de GPU, die er het
licht, de korrel en de kogel van maakt. Op het lijstje:

| | |
| --- | --- |
| GPU, alleen wat veranderde (zo draait het) | 59 beelden per seconde, 7 ms werk per beeld |
| CPU, alleen wat veranderde (`--gpu nee`) | 50 beelden per seconde, 13 ms werk per beeld |
| GPU, het hele scherm opnieuw | 27 ms per beeld |

Het beeld van de GPU wijkt hooguit 3 (van de 255) af van dat van de CPU.

## Naast de pagina gelegd

De generator trekt uit dezelfde xorshift32-reeks als de pagina, dus het
programma is met het origineel te vergelijken. `ref.js`
draait het script van `index.html` onder node met een nagebootste DOM en
schrijft dezelfde twee bestanden als `--dump`.

```sh
make check       # tekent zandtafel nog wat de pagina tekent?
make page-sha    # de hashes van de pagina zelf, voor page-check.env
```

`page-check.env` legt twee vergelijkingen vast, elk met de opties en de
sha256 van de hoogtekaart van de pagina. `check.sh` draait ze op de Mac,
`deploy.sh` in de armv7-omgeving van het lijstje, en de test van het image in
het echte systeem. Verandert `index.html` iets aan de patronen of het zand,
dan geeft `make page-sha` de nieuwe hashes.

**De generator** (`PAGE_CHECK`): vijf patronen golven, met het oude
stempelzand. Die hoogtekaarten zijn bit voor bit gelijk, op een Mac en op de
armv7-musl van het lijstje. Lussen en de kaleidoscoop lopen lange paden van
`sin`/`cos`/`atan2`, waar libm en V8 in het laatste bit kunnen verschillen;
na een reeks daarvan kan het beeld een paar pixels van de pagina afwijken,
wat niet te zien is. De patronen zelf zijn dezelfde: keuzes in de generator
hebben een speling (`EPS`), zodat zo'n laatste bit niet beslist.

**Het zand dat glijdt** (`SAND_CHECK`): hier zou zo'n laatste bit in de plaats
van de kogel de hele kaart doen verschillen, want de floats ronden het niet
weg. Daarom rijdt de kogel voor deze vergelijking een vaste baan
(`--proefbaan`): een spiraal en vijf rechte stukken over de bak, uitgerekend
met alleen optellen, aftrekken, vermenigvuldigen, delen en wortels. Die
rondt de processor volgens IEEE 754 af, in C net als in JavaScript, en de
pagina rekent het zand in float32 met `Math.fround` na elke bewerking, zoals
C met `float`. Om dezelfde reden gebruiken beide `sqrt` en geen `hypot`. De
hoogtekaarten zijn dan bit voor bit gelijk; het licht wijkt hooguit 2 (van
de 255) af, in een handvol pixels.

`-ffp-contract=off` voorkomt dat de compiler vermenigvuldigen en optellen
samenvoegt, wat meer van zulke verschillen zou geven. De korreltegel wordt
met hele getallen opgeteld, en Apple clang mag die lus niet vectoriseren:
dat ging aan de naad van de tegel mis.
