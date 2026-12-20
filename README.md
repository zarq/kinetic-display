# kinetic-display

Een kinetische zandtafel in software: een stalen kogel trekt groeven door een
ronde bak zand en tekent een eindeloze reeks patronen die elkaar overschrijven.
Het idee komt van de zandtafels waarin een magneet onder het blad een kogel
door het zand stuurt.

Dit is een proefversie voor de browser. Het doel is hetzelfde algoritme later
op een digitaal fotolijstje te draaien, met weinig geheugen en weinig
rekenkracht.

## Bekijken

Open `index.html` in een browser. Er is geen bouwstap en er zijn geen
afhankelijkheden, op de lettertypen van Google Fonts na.

- **Snelheid van de kogel:** van 2 tot 60.000 pixels per seconde.
- **Patroon afmaken:** rekent het lopende patroon in één keer door.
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

Gemeten in de browser bij een kaart van 720 × 720 pixels.

| Onderdeel | Omvang |
| --- | --- |
| Zandkaart | 506 kB, één byte per pixel |
| Toestand van de generator | ongeveer 100 bytes |
| Werk per stap | een vierkant van 15 × 15 pixels |
| Herhaling van de reeks | na ruim 180 miljoen patronen |

De parameters van een patroon komen uit een xorshift32-generator met vier
bytes toestand. Wie die vier bytes bewaart, gaat na een herstart verder waar
de reeks was gebleven.

## Nog te doen

- De generator gebruikt per stap een paar sinusberekeningen in drijvende
  komma. Of dat een opzoektabel moet worden, hangt af van de processor van
  het lijstje.
- De kaart en de vorm van de bak afstemmen op de resolutie en de vorm van het
  scherm.
- Bij luspatronen blijven de lussen in het eindbeeld niet staan, omdat latere
  windingen erdoorheen snijden. Een variant met een wisronde en wijder
  liggende windingen zou ze wel bewaren.
