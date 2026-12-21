# kinetic-display

Een kinetische zandtafel in software: een stalen kogel trekt groeven door een
bak zand en tekent een eindeloze reeks patronen die elkaar overschrijven.
Het idee komt van de zandtafels waarin een magneet onder het blad een kogel
door het zand stuurt.

Dit is een proefversie voor de browser. Het doel is het beeld op een digitaal
fotolijstje te krijgen: een Pix-Star van 10 inch met een scherm van
1024 × 768. Het beeld in de browser is daarom precies 1024 × 768 pixels.

## Bekijken

Open `index.html` in een browser. Er is geen bouwstap en er zijn geen
afhankelijkheden, op de lettertypen van Google Fonts na.

- **Snelheid van de kogel:** van 2 tot 60.000 pixels per seconde.
- **Patroon afmaken:** rekent het lopende patroon in één keer door.
- **Bak:** een ronde bak midden op het scherm, of schermvullend. Bij
  schermvullend loopt de kogel langs de rand van het scherm waar het patroon
  buiten beeld zou vallen. Wisselen strijkt het zand glad.
- **Soort patroon:** gemengd, alleen golven of alleen lussen. De keuze gaat in
  bij het volgende patroon.
- **Licht:** drie kleuren.

Een vast zaad kies je met een anker in het adres, bijvoorbeeld
`index.html#zaad-7`. Zonder anker krijgt elke keer laden een nieuwe reeks.

## Hoe het werkt

De code in `index.html` bestaat uit drie delen die los van elkaar naar C over
kunnen.

1. **Generator.** Elk patroon is een spiraal van het midden naar de rand of
   terug, waarvan de straal golft. Bij de soort "lussen" schuift de kogel ook
   heen en weer langs de cirkel, zodat hij zijn eigen spoor kruist zoals in
   een spirograaf. De buitenste punt van elke winding schuift precies één
   groefbreedte op, zodat een patroon al het oude zand overschrijft. Een
   patroon eindigt in het midden of aan de rand en het volgende begint daar.
2. **Zand.** Een hoogtekaart van één byte per pixel. De kogel stempelt er een
   groef met opgeduwde randen in.
3. **Licht.** Zet de helling van het zand om in een kleur uit een tabel van
   256 tinten, alleen voor het vlak dat is gewijzigd.

## Wat het kost

Gemeten in de browser bij een kaart van 1024 × 768 pixels.

| Onderdeel | Omvang |
| --- | --- |
| Zandkaart | 768 kB, één byte per pixel |
| Toestand van de generator | ongeveer 100 bytes |
| Werk per stap | een vierkant van 15 × 15 pixels |
| Herhaling van de reeks | na ruim 180 miljoen patronen |

De parameters van een patroon komen uit een xorshift32-generator met vier
bytes toestand. Wie die vier bytes bewaart, gaat na een herstart verder waar
de reeks was gebleven.

## Het lijstje

Wat ik over de Pix-Star heb kunnen vinden, met de bron erbij. Niets hiervan
is op het lijstje zelf getest.

- Het lijstje is een gesloten apparaat. Het toont foto's en video's en heeft
  geen manier om eigen software te installeren.
- De [specificaties](https://pix-star.com/specifications) van het huidige
  model van 10 inch (LUX 10) noemen een ARM A133 met vier kernen, 512 MB
  werkgeheugen, 16 GB opslag, een USB-poort en een SD-kaartlezer. Een ouder
  model kan minder hebben.
- Foto's: onder meer JPEG, PNG, GIF en BMP. Video: onder meer MP4.
- De diavoorstelling kent volgens de handleiding van Pix-Star tussenpozen van
  2 seconden tot 12 uur.
- Een [blog uit 2016](https://abhinavnarain.wordpress.com/2016/04/17/hacking-iot-devices/)
  beschrijft hoe iemand via de seriële poort op de printplaat een Linux-shell
  kreeg en eigen programma's vanaf een USB-stick kon starten. Het model staat
  er niet bij.

Daaruit volgen drie routes.

1. **Losse beelden.** De patronen vooraf doorrekenen en als genummerde foto's
   op een USB-stick of SD-kaart zetten. Het lijstje toont ze als
   diavoorstelling. Geen ingreep in het lijstje nodig.
2. **Video.** Hetzelfde, maar als MP4. Vloeiender, met een eindige lengte.
3. **Eigen programma op het lijstje.** Alleen via de seriële poort, met de
   kans dat het lijstje onbruikbaar wordt. Dit is de enige route waarbij het
   algoritme op het lijstje zelf draait en zich nooit herhaalt.

## Nog te doen

- De generator gebruikt per stap een paar sinusberekeningen in drijvende
  komma. Of dat een opzoektabel moet worden, hangt af van de processor van
  het lijstje.
- Een route naar het lijstje kiezen en die op het lijstje zelf testen.
- De kogel wordt nu door de pagina getekend en zit niet in het beeld zelf.
  Voor losse beelden of video moet hij in het beeld komen.
- Bij luspatronen blijven de lussen in het eindbeeld niet staan, omdat latere
  windingen erdoorheen snijden. Een variant met een wisronde en wijder
  liggende windingen zou ze wel bewaren.
