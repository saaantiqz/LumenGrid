# 05 — Real-world street lighting: sources and what LumenGrid does with them (1.1.2)

Research done 2026-12-21 with web search and the documents linked below. Only public, free sources were used;
nothing was bought and no site was signed into. Each value lists the region, the source, how sure we are, and
what LumenGrid chose. **Sure** = official or primary document; **fair** = a few local or secondary documents that
agree; **weak** = one secondary source, a market report or a manufacturer catalogue; **none** = not found.

Rule used throughout: real-world data wins over guesses; where nothing could be sourced, the 1.1.1 value is kept
and the table says so.

## 1. What X-Plane can show (sets the limits for everything below)

Read from X-Plane 12's own `Resources/bitmaps/world/lites/lights.txt` (read only, never edited).

| Property | What X-Plane 12 offers | Cost | Chosen |
|---|---|---|---|
| Brightness | `LIGHT_PARAM spot_params_bb_pm R G B INTENSITY DX DY DZ WIDTH`, intensity in candela | per light held (~30–40 ns each, measured) | used, per lamp |
| Dot size | "From V12 ... size became intensity expressed in candela": no separate size parameter. Billboard size follows intensity; screen size falls with distance by `LIGHT_PARAMS` decay 0.55 (global, inside lights.txt) | — | size is set through intensity only |
| Glare / halo | Controlled globally by `LIGHT_PARAMS` (glare fade-out distance); not per light | — | cannot differ per lamp type |
| Direction / cutoff | DX DY DZ + WIDTH ("a constant term that makes the billboard more omni"). X-Plane's own lamps point down with width −0.866 | free | tried in 0.17 (aimed lamps): the city faded at shallow angles. **Not used.** |
| Colour | R G B per light | free | used: technology, regional mix, ageing drift |
| Ground spill / road pools | `LIGHT_NAMED` street lights (SPILL_HW_DIR) | +301 ms per frame at city scale (measured 0.10) | **only X-Plane's own lamps** (first 750 m) |
| Flashing | FREQ/PHASE only on named HW lights, not on `spot_params_bb_pm` | — | failing lamps done with ANIM_hide on our own dataref |
| Time behaviour | ANIM_hide on per-instance datarefs | per change only | dusk switch-on groups, late-night off/dim, failing lamps |

**So a "lamp style" in X-Plane can only differ in intensity (which is also its size), colour, mounting height and
timing.** Beam shape and glare cannot be given per lamp without spill lights, which cost far too much.

X-Plane's own street-lamp intensities on this PC (the file was merged by another add-on on 2026-11-15, so other PCs
differ; LumenGrid now reads the file at start instead of assuming values):

| X-Plane light | cd | colour (R G B) | Used by |
|---|---|---|---|
| `LPS_street_light` | 8,625 | 0.93 0.74 0.55 | residential lamp models |
| `white_street_light` | 9,486 | 0.93 0.96 1.00 | white residential |
| `MH_street_light1` | 11,040 | 0.93 0.96 1.00 | metal halide |
| `lantern_street_light` | 6,900 | 0.93 0.96 1.00 | lanterns |
| `Hwy20Deg1_var1..3` | 13,214–18,721 | 0.60 0.72 0.93 | highway bar-mount lamps |
| `HwyLPSHighMast` | 66,074 | 0.60 0.72 0.93 | high masts |

## 2. Spacing, mounting height and arrangement

| Region / class | Real value | Source | Sure |
|---|---|---|---|
| USA local & collector | mounting ≥ 25 ft (7.6 m) local, ≥ 30 ft (9 m) arterial; local/collector spacing ≤ 150 ft (46 m) | [Irvine street lighting standard](https://cityofirvine.org/cmis/views/49728b6a-dbef-4e08-93e5-875d0e6ad888%253B1.0) | fair |
| USA collector (Phoenix) | ~200 ft (61 m), one side | [Phoenix street lighting](https://www.phoenix.gov:443/streetssite/Documents/097399.pdf) | fair |
| USA local (Queen Creek) | ~500 ft (150 m) single side; residential collector ~250 ft (76 m) | [Queen Creek standard](https://queencreekaz.gov/home/showpublisheddocument/35539/637679839446770000) | fair |
| USA arterial | 150 ft with twin arms in the median, 180 ft staggered (Irvine); 200–250 ft (Phoenix); typical heights 28–34 ft (Ankeny) | Irvine, Phoenix, [Ankeny](https://ankenyiowa.gov/DocumentCenter/View/2510) | fair |
| USA layouts | one-sided, opposite, staggered, median; spacing from photometric calculation, no fixed formula | [FHWA Lighting Handbook ch. 7](https://highways.dot.gov/safety/other/visibility/fhwa-lighting-handbook-august-2012/7-lighting-application) | sure |
| UK / Ireland residential | P4 class (BS 5489-1 / EN 13201), LED on 6 m columns | [Fingal County Council spec](https://fingal.ie/sites/default/files/2021-01/07-tic-public-lighting.pdf), [BS 5489-1 via Lincolnshire](https://www.lincolnshire.gov.uk/downloads/file/10050/british-standards-bs-5489-1-2020-design-of-road-lighting) | fair |
| Australia (Waverley) | nominally 30 m, staggered on opposite sides | [Waverley Council PDTM](https://www.waverley.nsw.gov.au/__data/assets/pdf_file/0020/178103/PDTM_RevG_12_K_Lighting.pdf) | weak |
| Japan residential | security lights (防犯灯) on utility poles, typical interval 30 m; Yokohama spec ≥ 18 m at class B+ | [Panasonic: security vs street lights](https://www2.panasonic.biz/jp/lighting/outdoor/street_security_light/about/), [Yokohama LED spec](https://www.city.yokohama.lg.jp/bousai-kyukyu-bohan/bohan/LED/R8sounding.files/0010_20260727.pdf) | fair |
| India (Delhi table) | A1 roads: ~12 m mounting, 35–40 m spacing | [Scribd copy, unofficial](https://www.scribd.com/document/510913544/Lighting-Standards-Rev-1) | weak |
| China, Brazil, India national codes | CJJ 45, NBR 5101, IS 1944 define the terms; tables not readable for free | [CJJ 45](https://codeofchina.com/standard/CJJ45-2006.html), [NBR 5101 summary](https://www.normas.com.br/visualizar/artigo-tecnico/1476/nbr-5101-procedimento-para-a-iluminacao-publica), [IS 1944](https://law.resource.org/pub/in/bis/S05/is.1944.1-2.1970.pdf) | none (values) |
| High masts | 38–53 m (125–175 ft), ~210 m apart; TxDOT 150 ft masts with 12 × 400 W HPS or 6 LED, 800–920 ft apart; Kentucky 1000 W HPS heads; North Dakota 10 heads | [Wikipedia: high-mast lighting](https://www.wikipedia.org/wiki/High-mast_lighting), [TxDOT high mast](https://www.txdot.gov/manuals/trf/hwi/lighting_equipment/luminaires-i1002293/configurations-i1002304.html), [KYTC](https://transportation.ky.gov/TrafficOperations/Documents/04-HM%20Notes%20(HM).pdf), [ND D-770-09](https://www.dot.nd.gov/sites/www/files/documents/Standard%20Drawings/D-770-09.pdf) | sure |

**What the scenery gives** (X-Plane's `roads.net` and `roads_EU.net`, read only): residential 40–50 m or 60–70 m,
primary 64–70 m on both sides, highways 48–96 m, ramps 55–66 m. **The EU network uses the same spacing as the US
one**, so European streets are sparser than real (25–35 m) and US suburbs denser than real (45–150 m).

**Chosen: keep the scenery's spacing.** X-Plane's own lamps (first 750 m) use it and can't be changed; thinning or
adding lamps only beyond 750 m would draw a ring where the density jumps. Instead the regional look comes from
brightness, colour, style and the extra lighting below.

## 3. Lamp output (lumens) and how bright a lamp looks

| Item | Value | Source | Sure |
|---|---|---|---|
| Residential LED | 3,000–6,600 lm, replaces up to 150 W HPS | [Kentucky PSC filing](https://psc.ky.gov/pscecf/2016-00370/tosterloh@sturgillturner.com/04182019110954/Closed/01104711.PDF) | fair |
| 100 W HPS equivalent | 39 W LED ≈ 5,150 lm | [BC Hydro LED chart](https://app.bchydro.com/content/dam/BCHydro/customer-portal/documents/accounts-billing/electrical-connections/street-light-led-technical-specs-chart.pdf) | sure |
| 400 W HPS | ≈ 50,000 lm; LED equivalent ≈ 25,000 lm | [Acuity Brands](https://insights.acuitybrands.com/industry-blog/upcoming-roadway-projects-forget-watts-and-think-lumen-output) | fair |
| LED vs HPS replaced | LED ~31 % fewer lumens, 39 % less power on average | [DOE GATEWAY (Kansas City)](https://www1.eere.energy.gov/buildings/publications/pdfs/ssl/2013_gateway-msslc_kc.pdf) | sure |
| Large LED cobra-head | 150 W ≈ 22,000 lm, B3-U0-G3 | (docs/01, LED Lighting Supply sheet) | weak |
| Cutoff limits | full cutoff: 0 cd at 90°, ≤ 100 cd per 1,000 lm at 80° | [Holophane guide](https://holophane.acuitybrands.com:443/-/media/Files/Holophane/resources/lighting%20guides/Outdoor_Environmental_Lighting_Guide%20pdf.pdf), [TxDOT glossary](https://www.txdot.gov/manuals/trf/hwi/resources/glossary-i1011993/cutoff-i1012744.html) | sure |
| Drop lens vs flat glass | drop lenses (old HPS) glare sideways; flat-glass LED much less | [RASC: the problem of glare](https://www.rasc.ca/sites/default/files/LightPollution-TheProblemofGlare.pdf), [LRC parking report](https://www.lrc.rpi.edu/programs/NLPIP/PDF/VIEW/SRParking.pdf) | fair |
| Photometric files | public IES mirrors used in 0.x are gone (404); manufacturer files need their sites | — | none |

Lumen ratios by class: residential ~5,000 lm : arterial ~11,000 : highway ~25,000 (LED) — about **1 : 2.2 : 5**.
X-Plane's own lamps use about **1 : 1.3 : 1.9**.

**Chosen:**
- **Absolute level:** our street lamps now take their intensity **from X-Plane's own lamp models** (read from
  lights.txt at start), so where ours take over at 750 m they are the same size and brightness. The 80 % default
  of the Brightness slider is the exact match.
- **Class ratio:** X-Plane's ratio is kept for street lamps, for the same hand-off reason; the real 1 : 2.2 : 5
  would make arterials and highways jump in size at 750 m. Highways still read brighter because they have lamps on
  both sides and in the median.
- **Extras** (no X-Plane counterpart): car-park area lights 1.9 × a residential lamp (15–30 klm area heads vs ~5 klm),
  junction high masts 3.5 × (masts are now 40 m tall, from the 38–53 m range). The physical ratio for a mast (6–12
  heads × 25–50 klm) would be 30–100 ×, but X-Plane turns intensity into dot size, and that read as "big dots in
  the air" in testing; 3.5 × is the brightest that still looked like a light and not a blob.

## 4. LED vs sodium per country and city (feeds the regional colour mix)

| Region | Finding | Source | Sure | Chosen (LED share of side streets / highways) |
|---|---|---|---|---|
| USA (all) | street/roadway LED 48.6 % in 2018, 28 % in 2016; forecast > 92 % by 2025 | [DOE 2020 LED adoption report](https://www.energy.gov/eere/ssl/articles/2020-led-adoption-report) | sure (2018) | 80 % / 60 % (2026 between the 2018 measure and the forecast) |
| Los Angeles | 98 % LED; post-tops 4000 K; County 2700 K | docs/01 §3 | sure | 95 % / 60 %, County share 2700 K |
| New York City | ~250,000 lamps to LED (4000 K, later 3000 K) | docs/01 | sure | kept |
| Montréal | all 132,000 lamps replaced, 3000 K chosen | [CBC](https://amp.cbc.ca/lite/story/1.3940889), [Montréal](https://montreal.ca/en/articles/street-lighting-replacement-all-light-fixtures-montreal-20159) | sure | new box: 98 % LED, 3000 K |
| Toronto / Surrey | 4000 K on arterials (Toronto); 3000 K local / 4000 K arterial (Surrey) | [Toronto file](https://www.toronto.ca/legdocs/mmis/2026/ex/bgrd/backgroundfile-285808.pdf), [Surrey](https://www.surrey.ca/services-payments/parking-streets-transportation/roads-safety/street-lights) | fair | Canada split 3000 K local, 4000 K arterial |
| Brazil | ~24 M points, 9.06 M LED (≈ 38–43 %); South 52 %, South-east 45 %, Centre-west 41 % | [Cenário Energia / EPE 2026](https://cenarioenergia.com.br/2026/12/14/led-ja-representa-43-da-iluminacao-publica-no-brasil-e-gera-economia-de-r-707-milhoes/) | fair | South America 45 % |
| Buenos Aires | 100 % LED since 2019, 158,000 luminaires | [Buenos Aires city](https://buenosaires.gob.ar/cambioclimatico/eficiencia-puertas-adentro) | sure | new box: 98 % |
| Mexico City | 340,000-point programme (2014), new LED in the Centro Histórico (2026) | [La Jornada](https://www.jornada.com.mx/2014/09/25/capital/040n1cap), [Infobae](https://www.infobae.com/mexico/2026/01/22/cdmx-alista-nueva-iluminacion-para-el-centro-historico/) | weak | kept (85 %) |
| UK | 3.9 M LED lanterns ≈ 55 % (2020); many counties 100 % since (Surrey, Norfolk); York 66 % (2024); National Highways 26 % LED | [UKRLG State of the Nation](https://ukrlg.ciht.org.uk/media/12713/sotn-report.pdf), [Surrey](https://www.surreycc.gov.uk/community/news/categories/roads-and-transport/surreys-streets-brightened-with-energy-saving-led-bulbs), [Norfolk](https://norfolk.gov.uk/article/63634/Norfolk-street-lighting-goes-green), [York KPI](https://www.data.gov.uk/dataset/06e6abb2-0933-41d2-b31e-84092b21b196/kpi-ces83a), [National Highways](https://nationalhighways.co.uk/national-highways-lighting-the-way-to-net-zero) | sure | 80 % / 45 % |
| France | LED share not found; colour capped at 3000 K (2700/2400 K in protected areas) since the 27 Dec 2018 order | [Ministère: arrêté 27/12/2018](https://www.ecologie.gouv.fr/politiques-publiques/arrete-du-27-decembre-2018-relatif-prevention-reduction-limitation-nuisances) | sure (colour) | kept 50 %, LED warm only |
| Germany | 11 % LED (2014, PwC); Stuttgart 34.9 % (2022); many fluorescent/mercury left (ESA) | [ZfK](https://www.zfk.de/energie/strom/led-kommt-bei-kommunen-nur-langsam-an), [Stuttgart report](https://www.domino1.stuttgart.de/web/ksd/KSDRedSystem.nsf/0/33D7641B23B538F5C12589E4002C371E/$File/Anlage%201%20Jahresbericht%202022.pdf), [ESA](https://www.esa.int/Science_Exploration/Human_and_Robotic_Exploration/ESA_astronauts_help_map_Europe_s_light_pollution_from_space) | fair | 50 % LED, 15 % of the rest white (fluorescent) |
| Netherlands | 32 % of national-road masts LED (Mar 2023), ~45 % (end 2024); towns ~18–54 % | [Kamerbrief 2023](https://zoek.officielebekendmakingen.nl/ah-tk-20222023-1922.pdf), [Kamerbrief 2024](https://zoek.officielebekendmakingen.nl/kst-32813-1410.pdf) | fair | in the Germany/Benelux box |
| Italy | ~10 M points, 65 % LED | [Il Fatto Quotidiano (ASSIL/Politecnico)](https://www.ilfattoquotidiano.it/2026/02/11/illuminazione-pubblica-un-disegno-di-legge-per-consumare-e-inquinare-meno-e-far-risparmiare-le-amministrazioni/8286507/) | fair | 70 % / 55 % |
| Spain | ~8.8 M points, ~6 M not modernised (≈ 30 % LED, inferred); Alicante 85 % | [MITECO 2024](https://www.miteco.gob.es/es/prensa/ultimas-noticias/2024/junio/el-miteco-asigna-100-millones-para-modernizar-el-alumbrado-publi.html), [Alicante](https://www.alicante.es/es/noticias/alicante-renueva-85-del-alumbrado-led-y-estrena-luminarias) | fair | 35 % / 30 % |
| Scandinavia | no national figure | — | none | kept |
| Moscow | > 61 % LED (latest), ~50 % (≈ 2023) | [m24](https://www.m24.ru/news/16122026/976516), [mos.ru](https://www.mos.ru/news/item/134591073/) | fair | new box: 60 % |
| UAE (Dubai) | only project-level LED swaps (tunnels 14,400, Sheikh Rashid St 900, Airport Rd 2,000) | [RTA](https://www.mediaoffice.ae/en/news/2023/june/13-06/rta-144000-eco-friendly-led-unit), [Gulf News](https://gulfnews.com/uae/transport/dubai-installs-2000-brighter-energy-saving-led-lights-on-airport-and-al-ittihad-roads-1.97801508) | fair | 55 % / 40 % (was 75 %: too high) |
| Saudi Arabia | plan to change all to LED; Riyadh 74,000 of > 290,000 lamps under contract | [Arab News](https://www.arabnews.pk/node/2522371), [Zawya](https://zawya.com/story/Saudi_NESCO_to_replace_74000_streetlamps_with_LEDs_in_Riyadh-SNG_208179919) | fair | Middle East 45 % |
| Egypt | 2.7 M LED installed (2021), Cairo full switch; residents petition for "yellow" light back (LEDs are cold white) | [The National](https://www.thenationalnews.com/business/energy/2021/08/17/egypt-to-replace-15-million-streetlights-with-energy-saving-alternatives), [Change.org petition](https://www.change.org/p/bring-back-welcoming-yellow-street-lighting-in-egyptian-cities) | fair | kept, cool share 40 % |
| India | 1.34 crore (13.4 M) LED street lights by Jan 2025 (SLNP) | [PIB Jan 2025](https://static.pib.gov.in/WriteReadData/specificdocs/documents/2025/jan/doc202516481801.pdf) | sure (count) | kept 75 %, mostly cool |
| Japan | road lights LED: national 44 %, expressways 36 %, towns 41 % (FY2022); Kinki 55 % (2024); LED default from April 2026 | [MLIT council](https://www.mlit.go.jp/policy/shingikai/content/001906789.pdf), [KKR GX 2024](https://www-1.kkr.mlit.go.jp/road/dgmx/gx/or2riv000000mlul-att/GX1_2024.pdf) | sure | Japan box: arterials 50 %, expressways 40 %; residential = security lights (cool LED) |
| South Korea | Seoul target 100 % by 2018 (not confirmed); Gangseo-gu 90.9 % | [Asiae](https://view.asiae.co.kr/en/article/2024022116454531727) | weak | own box: 85 % / 60 % |
| Singapore | > 99 % of ~110,000 LTA lamps LED (Feb 2023) | [MOT](https://www.mot.gov.sg/news-resources/newsroom/written-reply-by-minister-for-transport-ong-ye-kung-to-parliamentary-question-on-expected-timeline-for-completion-of-conversion-of-all-street-lights-to-led-lighting/), [Mothership](https://mothership.sg/2024/02/singapore-streetlights-orange-to-white) | sure | new box: 99 % |
| Jakarta | ~90,000 luminaires to LED (Philips) | [Signify](https://signify.com/en-in/our-company/news/press-release-archive/2016/20161115-philips-lighting-implements-one-of-the-worlds-largest-connected-street-lighting-systems-in-jakarta) | fair | kept (SE Asia) |
| Australia | 2.28 M lamps; SA Power Networks ~40 % LED; Ausgrid 190,000 converted, LED standard | [Energy Rating draft strategy](https://www.energyrating.gov.au/sites/default/files/2022-12/draft-streetlight-strategy.pdf), [SAPN](https://www.sapowernetworks.com.au/data/307760/leading-the-national-shift-to-led-streetlights/), [Ausgrid](https://ausgrid.com.au/in-your-community/in-your-neighbourhood/streetlights/led-streetlight-rollout) | fair | 70 % / 45 % |
| China, Africa, rest of Eastern Europe, Mexico, SE Asia, Scandinavia | no national figure found | — | none | kept |

Districts still convert in ~2 km patches (cities convert by contract area), and arterials sit between side
streets and highways, as before.

## 5. Colour temperature

| Item | Value | Source | Sure |
|---|---|---|---|
| HPS | ~2,000–2,100 K, deep orange | lamp spec sheets ([lamptech](https://www.lamptech.co.uk/Spec%20Sheets/D%20SHP%20GE%20LU400DX.htm)) | sure |
| France | ≤ 3000 K everywhere since 2018 | arrêté 27/12/2018 | sure |
| LA County | 2700 K | [LA County FAQ](https://pw.lacounty.gov/projects/uploads/2026/02/LED-Conversion-FAQ.pdf) | sure |
| Japan security lights | 5000 K units common (catalogue) | [Monotaro listing](https://www.monotaro.com/g/07801784/) | weak |
| Egypt | cold white LED (public petition) | petition above | fair |
| Ageing / binning | ±4 % per lamp (kept from 0.14) | — | none (kept) |

**Chosen:** a new 2700 K colour (heritage lanterns, LA County, warm conversions) joins HPS 2050 K, LED 3000 K,
4000 K and cool 5000–5700 K.

## 6. Which roads are lit

| Region | Practice | Source | Sure | Chosen (Auto setting) |
|---|---|---|---|---|
| Europe, rural roads | generally unlit, except motorways/dual carriageways near junctions and signal-controlled crossings | [CEDR](https://www.cedr.eu/docs/view/607854b7585c0-en) | sure | dark between towns (as 1.1.1) |
| Belgium (Wallonia) | central-reservation motorway lights off 22:00–05:00 since Sept 2022; interchanges stay lit | [Brussels Times](https://www.brusselstimes.com/belgium/290912/wallonia-to-switch-off-lighting-on-their-motorways) | sure | motorway lamps join the late-night switch-off |
| Netherlands | motorways dimmed 23:00–05:00 where busy, otherwise switched off | [SWOV](https://swov.nl/en/fact/lighting-what-road-safety-effect-partially-switching-public-lighting-motorways) | sure | as Belgium |
| USA | lighting by warrant (continuous freeway / complete / partial interchange lighting); rural areas are the "sparse" class; WV lights interchanges for safety only; Florida lights all interstate interchanges (2013) | [FHWA warrants](https://highways.dot.gov/safety/other/visibility/fhwa-lighting-handbook-august-2012/warranting-criteria), [WVDOT](https://transportation.wv.gov:443/highways/traffic/TEDs/TED101.pdf) | sure | **new: motorways and country roads between towns dark in the USA/Canada**, junction masts kept |
| Finland | lights switched off on low-traffic stretches | [Yle](https://yle.fi/news/3-12620355) | fair | dark (Europe rule) |
| Gulf, Turkey, China, Japan, Korea, India, Australia | not sourced | — | none | kept (lit) |

## 7. Late-night switch-off and dimming

| Region | Practice | Source | Sure | Chosen |
|---|---|---|---|---|
| France | 35 % of all communes switch off completely in the heart of the night (2025); 73 % of the 22,773 communes studied switch off fully or partly (2024–25) | [SDES 2025](https://www.statistiques.developpement-durable.gouv.fr/la-pollution-lumineuse-en-france-en-2023-0), [Maire-info / Cerema](https://www.maire-info.com/energie/extinction-eclairage-public-la-nuit-une-pratique-adoptee-par-73--communes-entre-2024-2025--article-30907), [Banque des territoires](https://www.banquedesterritoires.fr/eclairage-public-les-extinctions-nocturnes-ont-progresse-entre-2014-et-2024) | sure | **by commune-sized district (3 km): 45 % of districts outside dense cores go dark** (side streets), 20 % of LED dimmed |
| UK | Warwickshire 63 % part-night; North Yorkshire ~60 % off midnight–5 am; Somerset off midnight–5:30 or −50 %; Hampshire dims residential roads | [Warwickshire](https://www.warwickshire.gov.uk/strategies-policies-legislation/street-lighting-standards/2), [North Yorkshire](https://www.northyorks.gov.uk/roads-parking-and-travel/street-lights-traffic-lights-and-signage/street-lighting-improvements), [Somerset](https://www.somerset.gov.uk/roads-and-transport/reduction-of-street-lighting-in-somerset), [Hampshire](https://www.hants.gov.uk/aboutthecouncil/haveyoursay/consultations/future-services-consultation/street-lighting-insight-summary) | fair (counties only; cities stay lit) | 35 % of districts outside cores dark, 50 % of LED dimmed |
| Germany | town examples only (Weimar −50 % 1–5 am on paths; Leipzig, Dresden no cuts) | [Ökotest/dpa](https://www.oekotest.de/freizeit-technik/Wegen-gestiegener-Strompreise-Erste-Staedte-sparen-bei-Strassenbeleuchtung_12752_1.html) | weak | 15 % of districts outside cores: every other lamp off; 30 % of LED dimmed |
| Belgium / Netherlands motorways | see §6 | | sure | motorway lamps off at night |
| Scandinavia, Australia/NZ | not sourced beyond 1.1.1 | — | none | kept |
| Window | France "cœur de nuit", UK midnight–5:00/5:30, Wallonia 22–05 | sources above | fair | kept 00:30–05:00 (one window: instances share one clock) |

Dense cores stay lit (Paris, Lyon, London, Leipzig keep their lights): a district counts as a core where its pieces
hold more than ~150 lamps per km².

## 8. Lamp styles

| Style | Where (real) | Source | X-Plane can show | Chosen |
|---|---|---|---|---|
| Cobra-head / flat LED | US and most roads | FHWA, DOE | intensity, colour | default |
| Heritage lanterns | Paris: 65,000 candelabra, 12,000 "de style" (18 %); old centres of European cities | [Ville de Paris](https://cdn.paris.fr/paris/2024/12/18/support-de-presentation-en-ligne-travaux-dans-le-quartier-securite-et-prevention_compressed-Nfxv.pdf) | lower, warmer, dimmer | **new:** in ~25 listed historic centres, 35 % of side-street lamps: 2700 K, 0.6 × intensity, 4.5 m |
| Japanese security lights | residential streets, on utility poles, 5000 K | Panasonic, Monotaro | cool, dim | **new:** Japan's side streets cool-white, unlit-road lamps 0.5 × |
| High masts | motorway interchanges | §2 | height, intensity | 40 m (was 25 m), 3.5 × |
| Car-park floodlights | commercial strips | — | intensity | 1.9 × |
| Intersection lighting | US/EU practice: corner luminaires at signalised junctions | FHWA ch. 7 | extra lamps | **new:** two corner lamps where lit main roads meet |
| Roundabouts | — | — | — | not done: the scenery's road network does not mark them |
| Low-pressure sodium, mercury | mostly gone (EU mercury ban 2015) | — | — | not modelled |

## 9. Time behaviour

| Item | Real | Source | Sure | Chosen |
|---|---|---|---|---|
| HPS warm-up | 3–5 min; starts dim pink/red, then orange | [Penn State EGEE 102](https://courses.ems.psu.edu/egee102/node/2366), [Philips SDW-T](https://www.lamptech.co.uk/Spec%20Sheets/D%20SHP%20Philips%20SDWT50.htm), [GE Lucalox](https://www.lamptech.co.uk/Spec%20Sheets/D%20SHP%20GE%20LU400DX.htm) | sure | not shown: a colour change needs a second copy of every sodium light (doubles held lights for 5 minutes a day) |
| LED switch-on | instant | — | sure | instant |
| Photocell spread | not found | — | none | kept: first lamps at sun +1.5°, all on by −3°, 4 groups |
| Burned-out / failing | not found | — | none | kept 1.5 % dark, 1/300 HPS and 1/1000 LED cycling |

## 10. Brightness of whole cities from above

| Item | Value | Source | Sure |
|---|---|---|---|
| USA vs Europe | US cities emit ~3 × more light per person (wider roads, low-density suburbs on lit roads) | [Falchi et al. 2019](https://payneinstitute.mines.edu/light-pollution-in-usa-and-europe-the-good-the-bad-and-the-ugly/) | sure |
| City radiance | VIIRS medians from 0.9 (rural Australia) to 446 nW/cm²/sr (Taiwanese cities); Jakarta port ~130 vs < 10 at the city edge | [Small et al.](https://arxiv.org/pdf/2109.06913), [World Bank](https://blogs.worldbank.org/en/opendata/shedding-light-night-lights-data-dmsp-vs-viirs) | fair |
| Per-city VIIRS values for LA, NYC, Frankfurt, London, Paris, Tokyo, Dubai, Delhi, São Paulo | lightpollutionmap.info needs an API key for point queries; NOAA monthly composites are multi-GB rasters | — | none |

**Chosen:** commercial car-park lighting along main roads follows the per-person ratio: full in the Americas, Gulf
and Australia, 0.5 × in Europe and Japan. The per-city check is done by eye on the benchmark screenshots (see the
1.1.2 report), not against satellite numbers.
