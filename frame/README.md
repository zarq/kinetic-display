# De zandtafel op het lijstje

De simulatie uit `../index.html` als programma in C, schermvullend op het
scherm van de Pix-Star. Een kogel trekt patronen door het zand, het ene na
het andere: golven, lussen, sterren, facetten, wervels, vlechten en
ijskristallen, elk over wat het vorige achterliet.

`zandtafel.c` volgt het script van de pagina deel voor deel en met dezelfde
namen: de generator (de baan van de kogel), het zand (een hoogtekaart van
één byte per pixel) en het licht (van hoogte naar kleur, alleen voor het vlak
dat veranderde). Het tekent via DRM/KMS, met twee buffers en page flips,
zonder bibliotheken naast libc en libm: de kernel van het lijstje heeft geen
`/dev/fb0` en het systeem geen grafische laag.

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
  niet, de rest wel.
- Het lettertype voor de tekstvakken op `/usr/share/zandtafel/osd.psf`
  (PSF2, nu Terminus vet 16 × 32 uit Alpine); zonder werken de toetsen, maar
  zonder tekst.
- Een schrijfbare `/var/lib/zandtafel/` voor de bewaarde instellingen.
- Esc sluit af met status 0; de dienst ziet dat als gestopt, niet als
  vastgelopen.

## Toetsen

Op een USB-toetsenbord. Elke toets laat even onder in beeld zien wat hij
deed.

| Toets | |
| --- | --- |
| Esc | stoppen en het scherm aan de console geven (`rc-service zandtafel start` brengt het terug) |
| ← → | langzamer / sneller, ×1,25 per stap, van 2 tot 60.000 px/s zoals de schuif op de pagina |
| ↑ ↓ | helderder / donkerder; 0 zet het scherm uit, Esc zet het weer aan |
| + − | kogel en groeven groter / kleiner (0,7× tot 2×, met vers zand) |
| spatie | pauze / verder |
| Enter | dit patroon meteen afmaken |
| L | licht: warm, maan, amber |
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
| OK | licht: warm, maan, amber | L |

Ingedrukt houden herhaalt bij de pijlen, net als op een toetsenbord. Naar
de console gaat alleen met Esc op een toetsenbord.

De bewegingssensor laat het scherm aan. Komt er na vijf minuten zonder
beweging weer iemand langs, dan staan de knoppen twaalf seconden in beeld,
behalve als er al een tekstvak staat.

Wat de toetsen instellen (snelheid, licht, bak, patronen, grootte,
helderheid) staat in `/var/lib/zandtafel/state` en geldt bij de volgende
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
          [--light warm|moon|amber] [--size 0.7..2]
          [--font FILE.psf] [--state FILE] [--stats SECONDS]
zandtafel --dump FILE.ppm [--scenes N] [--ball] [--osd TEXT] [dezelfde opties]
zandtafel --version
```

| | |
| --- | --- |
| `--seed N` | de reeks patronen; hetzelfde getal als `#zaad-N` op de pagina geeft dezelfde patronen |
| `--speed` | snelheid van de kogel in pixels per seconde (standaard 30; op de pagina 643) |
| `--bak` | `rond`: een ronde bak in een donkere lijst (standaard); `vol`: zand tot de randen |
| `--kind` | `gemengd` (standaard): alle vormen door elkaar; `golven`, `lussen`; `kaleidoscoop`: alle vijf de hoekige vormen, of één ervan: `ster`, `facetten`, `wervels`, `vlecht`, `kristal` |
| `--light` | `warm`, `moon` of `amber` (standaard) |
| `--size` | kogel en groeven, 0,7 tot 2: 1 is die van de pagina, 2 (standaard) is op het lijstje gekozen |
| `--font`, `--state` | een ander lettertype of een ander bestand voor de bewaarde instellingen |
| `--stats` | zo vaak de beelden per seconde en waar de tijd heen gaat in syslog, in plaats van elke 5 minuten |
| `--dump` | geen scherm: N hele patronen tekenen en het beeld wegschrijven, met `FILE.ppm.h` (de hoogtekaart) |
| `--ball`, `--osd` | bij `--dump`: de kogel, of een tekstvak, in het beeld |

De patronen in de [README](../README.md) zijn zo gemaakt, en dus na te maken:

```sh
make
./zandtafel --dump vlecht.ppm --seed 3 --scenes 8 --ball
./zandtafel --dump vol.ppm --seed 7 --scenes 3 --bak vol --ball
```

## Naast de pagina gelegd

De generator trekt uit dezelfde xorshift32-reeks als de pagina, dus het
programma is met het origineel te vergelijken. `ref.js`
draait het script van `index.html` onder node met een nagebootste DOM en
schrijft dezelfde twee bestanden als `--dump`.

```sh
make check       # tekent zandtafel nog wat de pagina tekent?
make page-sha    # de hash van de pagina zelf, voor page-check.env
```

`page-check.env` legt de vergelijking vast: de opties en de sha256 van de
hoogtekaart van de pagina. `check.sh` draait die op de Mac, `deploy.sh` in de
armv7-omgeving van het lijstje, en de test van het image in het echte
systeem. Verandert `index.html` iets aan de patronen, dan geeft
`make page-sha` de nieuwe hash.

Voor golven zijn de hoogtekaarten bit voor bit gelijk, op een Mac en op de
armv7-musl van het lijstje. Lussen en de kaleidoscoop lopen lange paden van
`sin`/`cos`/`atan2`, waar libm en V8 in het laatste bit kunnen verschillen;
na een reeks daarvan kan het beeld een paar pixels van de pagina afwijken,
wat niet te zien is. De patronen zelf zijn dezelfde: keuzes in de generator
hebben een speling (`EPS`), zodat zo'n laatste bit niet beslist.
`-ffp-contract=off` voorkomt dat de compiler vermenigvuldigen en optellen
samenvoegt, wat meer van zulke verschillen zou geven.
