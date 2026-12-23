# kinetic-display

Een kinetische zandtafel in software. Een stalen kogel trekt groeven door een
bak zand en tekent een eindeloze reeks patronen, elk over het vorige heen. Het
idee komt van de zandtafels waarin een magneet onder het blad een kogel door
het zand stuurt.

<p align="center">
  <img src="docs/afbeeldingen/zandtafel.gif" width="480" alt="De kogel tekent een zespuntige vlecht over een ouder patroon heen">
  <br>
  <em>Eén patroon, versneld. Op het lijstje doet de kogel hier een kwartier over.</em>
</p>

Het draait op twee plekken, met dezelfde patronen:

- **in de browser:** open `index.html`, zonder installatie of bouwstap
- **op een digitaal fotolijstje:** een Pix-Star van 10 inch, met een programma in
  C dat het scherm rechtstreeks aanstuurt ([frame/README.md](frame/README.md))

<p align="center">
  <img src="docs/afbeeldingen/lijstje.jpg" width="600" alt="Het fotolijstje op tafel, met een sterrenvlecht half getekend over het vorige patroon">
  <br>
  <em>De zandtafel op de Pix-Star, bezig aan een sterrenvlecht.</em>
</p>

## Wat het tekent

Zes soorten patronen wisselen elkaar af in willekeurige volgorde. Van elk
patroon worden ook alle maten en hoeken geloot, dus je ziet vrijwel nooit twee
keer hetzelfde.

| Golven | Lussen | Ster in ster | Facetten |
| :---: | :---: | :---: | :---: |
| <img src="docs/afbeeldingen/golven.jpg" width="190" alt="Golven rond het midden"> | <img src="docs/afbeeldingen/lussen.jpg" width="190" alt="Een bloem van lussen"> | <img src="docs/afbeeldingen/ster.jpg" width="190" alt="Een hoekige spiraal in stervorm"> | <img src="docs/afbeeldingen/facetten.jpg" width="190" alt="Gearceerde vlakken"> |

| Wervels | Sterrenvlecht | IJskristal | Nog een ijskristal |
| :---: | :---: | :---: | :---: |
| <img src="docs/afbeeldingen/wervels.jpg" width="190" alt="Ingedraaide veelhoeken"> | <img src="docs/afbeeldingen/vlecht.jpg" width="190" alt="Banden die over elkaar heen liggen"> | <img src="docs/afbeeldingen/ijskristal.jpg" width="190" alt="Een ijskristal met zes armen"> | <img src="docs/afbeeldingen/ijskristal-2.jpg" width="190" alt="Een ijskristal met vier armen"> |

Golven en lussen zijn samen één soort: een spiraal waarvan de straal golft. De
andere vijf werken als een [kaleidoscoop](#kaleidoscoop).

Het zand kan ook het hele scherm vullen, en er zijn drie vaste kleuren licht:

| Amber | Warm | Maanlicht |
| :---: | :---: | :---: |
| <img src="docs/afbeeldingen/vol-amber.jpg" width="260" alt="Wervels, schermvullend in amber licht"> | <img src="docs/afbeeldingen/vol-warm.jpg" width="260" alt="Sterrenvlecht, schermvullend in warm licht"> | <img src="docs/afbeeldingen/vol-maan.jpg" width="260" alt="Golven, schermvullend in maanlicht"> |

Het vierde licht, zon, volgt de stand van de zon: 's nachts zwak roodoranje,
overdag helder wit, en daartussen een geleidelijke overgang. Op het lijstje
gaat de achtergrondverlichting mee, van 5 % 's nachts tot vol overdag.

| Nacht | Zonsopgang | Ochtend | Dag |
| :---: | :---: | :---: | :---: |
| <img src="docs/afbeeldingen/zon-nacht.jpg" width="190" alt="De vlecht in zwak roodoranje licht, de zon 10° onder de horizon"> | <img src="docs/afbeeldingen/zon-opgang.jpg" width="190" alt="De vlecht in oranje licht, de zon op de horizon"> | <img src="docs/afbeeldingen/zon-ochtend.jpg" width="190" alt="De vlecht in warm, bijna wit licht, de zon 6° boven de horizon"> | <img src="docs/afbeeldingen/zon-dag.jpg" width="190" alt="De vlecht in helder wit licht"> |

## Bekijken

Open `index.html` in een browser. Er is geen bouwstap en er zijn geen
afhankelijkheden, op de lettertypen van Google Fonts na.

![De pagina: links het scherm van het lijstje, rechts de bediening](docs/afbeeldingen/pagina.jpg)

- **Snelheid van de kogel:** van 2 tot 60.000 pixels per seconde.
- **Patroon afmaken:** rekent het lopende patroon in één keer door.
- **Bak:** een ronde bak midden op het scherm, of schermvullend. Bij
  schermvullend loopt de kogel langs de rand van het scherm waar het patroon
  buiten beeld zou vallen. Wisselen strijkt het zand glad.
- **Zand:** zand dat opzij gaat en wegglijdt (standaard, zoals op het
  lijstje), of het oude stempelzand. Wisselen strijkt het zand glad.
- **Soort patroon:** gemengd, alleen golven, alleen lussen of alleen
  kaleidoscoop. De keuze gaat in bij het volgende patroon.
- **Kogel en groef:** 1×, 1,5× of 2×, de maat van het lijstje. Wisselen strijkt
  het zand glad.
- **Licht:** drie vaste kleuren, of de zon (standaard). Bij de zon schuift
  "Tijd van de dag" door de dag van vandaag, en zet "nu" het weer op de
  klok. De zon staat hier boven De Bilt.

Een vast zaad kies je met een anker in het adres, bijvoorbeeld
`index.html#zaad-7`. Zonder anker krijgt elke keer laden een nieuwe reeks.

## Hoe het werkt

De code in `index.html` bestaat uit drie delen die los van elkaar naar C over
kunnen.

1. **Generator.** Een golf of lus is een spiraal van het midden naar de rand of
   terug, waarvan de straal golft. Bij de soort "lussen" schuift de kogel ook
   heen en weer langs de cirkel, zodat hij zijn eigen spoor kruist zoals in
   een spirograaf. De buitenste punt van elke winding schuift precies één
   groefbreedte op, zodat een patroon al het oude zand overschrijft. Een
   patroon eindigt in het midden of aan de rand en het volgende begint daar.
   De andere helft van de generator maakt de [kaleidoscoop](#kaleidoscoop).
2. **Zand.** Een hoogtekaart met een float per pixel. De kogel drukt zijn
   ronde onderkant erin, en het zand dat hij wegdrukt komt voor hem en naast
   hem terecht: er gaat niets verloren. Wat daarna steiler staat dan de
   storthoek van 30° glijdt naar beneden, en van de kammen kruipt wat zand af,
   zodat ze rond worden. Kruist de kogel een oudere groef, dan duwt hij de
   kammen daarvan opzij en valt er zand in. Het oude model, nog te kiezen,
   stempelt een vast profiel in een kaart van één byte per pixel.
3. **Licht.** Valt van linksboven, met een aandeel vanaf de rand, en rekent
   per pixel de helling en hoe hol het zand ligt, alleen voor het vlak dat is
   gewijzigd. Daaroverheen ligt de korrel van het zand, een naadloze tegel
   van 512 × 512, waarin hier en daar een korrel zacht oplicht. De kogel is
   van staal: hij krijgt de kleur van het licht en spiegelt naar zijn rand
   toe het zand. Bij het licht zon hangen de kleur en de sterkte af van hoe
   hoog de zon staat, uitgerekend uit de klok voor een vaste plek.

## Op het lijstje

Het begon als proefversie voor de browser, met als doel het algoritme op een
Pix-Star te laten draaien. Het beeld in de browser is daarom precies zo groot
als het scherm van dat lijstje: 1024 × 768 pixels.

`frame/zandtafel.c` volgt het script van de pagina deel voor deel en tekent
voor dezelfde instellingen dezelfde patronen, golven zelfs bit voor bit. Het
zand dat glijdt komt op een vaste proefbaan ook bit voor bit hetzelfde uit
(`make -C frame check`). Op het lijstje rekent de GPU het licht. Het systeem op de SD-kaart komt uit
[vphoto-frame-linux](https://github.com/zarq/vphoto-frame-linux), branch
`pixstar`, dat deze repository als submodule opneemt. `frame/deploy.sh` zet
een nieuwe versie op een draaiend lijstje, zonder de kaart opnieuw te
schrijven.

## Kaleidoscoop

Naast de spiraal zijn er vijf hoekige vormen. Een motief ligt vast in één
segment van 90°, 60°, 45° of 30° en wordt rondom gespiegeld of gedraaid. Alles
aan een patroon wordt geloot: de vorm, het segment, spiegelen of draaien, de
stand van het geheel en de parameters van de vorm zelf.

Bij "gemengd" komen de zes vormen (de vijf hieronder en golven/lussen als
zesde) elke ronde één keer langs, in willekeurige volgorde en nooit twee keer
dezelfde achter elkaar. De kogel blijft in één ononderbroken lijn rijden.
Gemiddelde weg per patroon in de ronde bak bij maat 2, en de tijd die dat op
het lijstje kost bij 30 pixels per seconde:

| Vorm | Weg | Tijd | Oud patroon |
| --- | --- | --- | --- |
| Golven en lussen | 63.000 px | 35 min | verdwijnt |
| Ster in ster | 47.000 px | 26 min | verdwijnt |
| Facetten | 60.000 px | 33 min | verdwijnt |
| Wervels | 55.000 px | 31 min | schemert hier en daar door |
| Sterrenvlecht | 28.000 px | 16 min | blijft ertussen zichtbaar |
| IJskristal | 22.000 px | 12 min | blijft ertussen zichtbaar |

De kogel strijkt nooit tussendoor glad: elk patroon gaat over het vorige heen,
en wat hij niet raakt blijft liggen. Van zijn plek rijdt hij recht naar het
begin van het nieuwe patroon, dat zo gedraaid is dat dit een kort stukje is.

Bij wervels en ijskristal vult de generator zelf de lege plekken op, zodat elke
variant het vlak vult. Een doolhof is geprobeerd en afgevallen: te chaotisch.

`concepten/kaleidoscoop.html` is de proef waar dit uit komt. Die laat de vormen
naast elkaar zien; elke variant heeft een vast adres, bijvoorbeeld
`concepten/kaleidoscoop.html#facetten-45-spiegel-2`.

## Wat het kost

Gemeten in de browser bij een kaart van 1024 × 768 pixels.

| Onderdeel | Omvang |
| --- | --- |
| Zandkaart | 3 MB, een float per pixel (stempelzand: 768 kB, één byte per pixel) |
| Korrel | 1 MB, een tegel van 512 × 512 met vier bytes per pixel |
| Toestand van de generator | ongeveer 100 bytes, plus de baan van een kaleidoscoop |
| Werk per stap | een vierkant van 17 × 17 pixels bij maat 1, 33 × 33 bij maat 2; om de stap glijdt het zand in een iets groter vierkant |
| Harken | een heel patroon: in de browser ongeveer een seconde, schermvullend twee tot vier |
| Herhaling van de reeks | na een paar miljoen patronen |

De parameters van een patroon komen uit een xorshift32-generator met vier
bytes toestand.

## Het lijstje

Een Pix-Star van 10 inch met een scherm van 1024 × 768.

### Wat er op het moederbord staat

Afgelezen van foto's van de print. Niets hiervan is elektrisch gemeten.

| Onderdeel | Opschrift | Betekenis |
| --- | --- | --- |
| Print | `A33_FRAME_NEW_V3.4`, `2018.11.22`, `RCX.2040` | ontwerp rond de Allwinner A33 |
| Processor (U2) | Allwinner, `L3130BA 63P4` | volgens de naam van de print een A33: vier Cortex-A7-kernen |
| Voedingschip (U3) | `AXP223` | de vaste metgezel van de A33 |
| Werkgeheugen (U1) | Samsung `K4B4G1646E-BYMA` | 4 Gbit DDR3, dus 512 MB |
| Opslag (U4) | Samsung `KLM8G1GETF-B041` | 8 GB eMMC |
| Wifi (U27) | AMPAK `AP6236` | wifi op 2,4 GHz en bluetooth |
| J12 | `UART2`, vier gaatjes, niet bestukt | seriële poort |
| Verder | SD-kaartlezer (J7), USB-A (J10), koptelefoonuitgang (J13), knoopcel voor de klok (BT1), zeven knoppen | |

### Wat dat betekent

- Het lijstje is ruim sterk genoeg. De zandkaart van 768 kB is een fractie van
  de 512 MB werkgeheugen, en de processor heeft aan één stap per beeld niets
  te doen.
- De opstartcode van Allwinner-processors zoekt eerst op de SD-kaart naar een
  opstartbaar systeem en pas daarna op de interne opslag
  ([documentatie van U-Boot](https://docs.u-boot-project.org/en/latest/board/allwinner/sunxi.html)).
  De kaartlezer zit op de eerste kaartaansluiting, en een eigen Linux start
  vanaf de SD-kaart zonder dat de interne opslag verandert: die schakelt het
  systeem op de kaart niet eens in.
- Voor een ander lijstje met een A33 bestaat dit al:
  [vphoto-frame-linux](https://github.com/whybutter/vphoto-frame-linux) start
  een gewone Linux-kernel vanaf een microSD-kaart en laat de interne opslag
  ongemoeid. Die print en dat scherm zijn anders, dus het is een voorbeeld en
  geen kant-en-klare oplossing.
- Op de A33 kunnen de pinnen PB0 en PB1 zowel UART2 als de console (UART0)
  zijn. De aansluiting J12 is daarom een goede kandidaat voor de
  opstartmeldingen.

Uit de instellingen van het bestaande systeem, en op het lijstje beproefd:
het scherm hangt aan LVDS (18 bits, 1024 × 768). De achtergrondverlichting
gaat aan met PL5 en wordt gedimd met PWM0 op PH0, hoog is licht.

### Wat nog onbekend is

- Welk systeem er nu op draait (Android of een kale Linux).
- Of J12 werkelijk de console is, en op welke spanning.

## Nog te doen

- De opstartmeldingen van het lijstje uitlezen via J12.
- Op de pagina wordt de kogel apart getekend en zit hij niet in het beeld
  zelf. Het C-programma tekent hem wel in het beeld (`--dump --ball` voor
  losse beelden).
- Bij luspatronen blijven de lussen in het eindbeeld niet staan, omdat latere
  windingen erdoorheen snijden. Een variant met een wisronde en wijder
  liggende windingen zou ze wel bewaren.
