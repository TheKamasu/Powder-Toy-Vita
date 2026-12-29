# Реакции элементов: наш порт vs эталон The Powder Toy v100.1.400

Дата: 2026-12-27. Метод: из тел `Update` эталона (`src/simulation/elements/*.cpp`, включая свободные функции `update`) и его температурных переходов собрано множество PT_-типов, с которыми элемент взаимодействует; из тел наших обработчиков в `sim.c` (диспетчер `process_tiles`) и таблиц переходов `materials.c` — аналогичное множество. Разность множеств = пробелы/расширения. Оговорки: реакции, живущие в ядре эталона (`Simulation.cpp`: горение по Flammable, движение порошков/жидкостей/газов, стены, GOL), в матрицу не входят — по ним см. `COMPARISON.md`; эвристика по PT_-токам может включать служебные упоминания и boilerplate-переходы.

## Сводка

| Вердикт | Число |
|---|---|
| ПРОБЕЛЫ | 67 |
| ПАРИТЕТ (нет реакций) | 53 |
| ПАРИТЕТ РЕАКЦИЙ | 41 |
| GOL-тип (ядро эталона) | 24 |
| СТЕНА (ядро эталона) | 19 |
| НАШИ РАСШИРЕНИЯ | 14 |
| ПРОБЕЛЫ (частично) | 12 |
| ТОЛЬКО У НАС | 7 |
| РАСХОЖДЕНИЕ | 7 |

## Самые большие пробелы (топ-25 по числу потерянных реакций)

| Элемент | Потеряно | Что именно |
|---|---|---|
| PT_FIRE | 36 | BCOL, BMTL, BRMT, CLST, CNCT, CRMC, GLAS, GOLD, HEAC, INSL, IRON, LAVA, LITH, LRBD, METL, NBLE, NSCN, O2, PHOT, PLUT, PQRT, PSCN, PTNM, QRTZ, RBDM, ROCK, SALT, SAND, SLCN, SPNG, SPRK, STNE, THRM, TTAN, TUNG, URAN |
| PT_SPRK | 35 | BMTL, BRMT, DSTW, EMP, ETRD, GPMP, H2, HSWC, INSL, INST, INWR, IRON, LCRY, LIGH, LRBD, METL, NBLE, NSCN, NTCT, O2, PBCN, PLSM, PPIP, PSCN, PTCT, PUMP, QRTZ, RBDM, RSSS, RSST, SLTW, SWCH, TESC, TUNG, WATR |
| PT_DTEC | 15 | BIZR, BIZRG, BIZRS, BRAY, FILT, INSL, INWR, LIFE, NTCT, PHOT, PTCT, RSSS, SLTW, SPRK, WATR |
| PT_EXOT | 15 | BREC, CFLM, CLNE, DMND, GOLD, LAVA, NBHL, PCLN, PROT, PRTI, PRTO, TTAN, VIBR, VOID, WARP |
| PT_GEL | 12 | BASE, CBNW, CLST, CO2, DSTW, FRZW, GOO, PSTE, SALT, SLTW, SPNG, WATR |
| PT_PBCN | 12 | BCLN, CLNE, LAVA, LIFE, LIGH, NSCN, PCLN, PHOT, PSCN, SPRK, STKM, STKM2 |
| PT_PCLN | 12 | BCLN, CLNE, LAVA, LIFE, LIGH, NSCN, PBCN, PHOT, PSCN, SPRK, STKM, STKM2 |
| PT_LSNS | 10 | FILT, INSL, INWR, METL, NTCT, PTCT, RSSS, SLTW, SPRK, WATR |
| PT_PROT | 10 | AMTR, CO2, NBLE, O2, PLSM, PLUT, POLO, SING, TUNG, URAN |
| PT_SPNG | 10 | CBNW, CLST, CO2, DSTW, FRZW, PSTE, SALT, SLTW, WATR, WTRV |
| PT_TSNS | 10 | FILT, INSL, INWR, METL, NTCT, PTCT, RSSS, SLTW, SPRK, WATR |
| PT_ARAY | 9 | BRAY, FILT, INST, INWR, PSCN, SPRK, STOR, SWCH, WIFI |
| PT_PLNT | 9 | CO2, GOO, LAVA, O2, SEED, SMKE, VINE, WATR, WOOD |
| PT_PSNS | 9 | FILT, INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR |
| PT_SEED | 9 | CBNW, DEUT, DSTW, MWAX, PLNT, SAND, SLTW, SPNG, WATR |
| PT_VSNS | 9 | FILT, INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR |
| PT_BCLN | 8 | CLNE, LAVA, LIFE, LIGH, PBCN, PCLN, STKM, STKM2 |
| PT_BTRY | 8 | INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR |
| PT_CLNE | 8 | BCLN, LAVA, LIFE, LIGH, PBCN, PCLN, STKM, STKM2 |
| PT_CONV | 8 | BCLN, CLNE, DMND, LIFE, PBCN, PCLN, STKM, STKM2 |
| PT_DRAY | 8 | FIGH, INWR, LIFE, METL, PSCN, SPRK, STKM, STKM2 |
| PT_DSTW | 8 | BASE, FIRE, LRBD, RBDM, SALT, SLTW, SMKE, WATR |
| PT_FOG | 8 | BCLN, CLNE, DSTW, GAS, PBCN, PCLN, RIME, SPRK |
| PT_PHOT | 8 | BGLA, FILT, ISOZ, ISZS, PQRT, QRTZ, RSSS, RSST |
| PT_RSST | 8 | BCLN, BCOL, CLNE, FIRW, FSEP, GUNP, PBCN, PCLN |

## Только у нас (нет в эталоне)

| Элемент | Реакции у нас |
|---|---|
| PT_ANDG | — |
| PT_GENR | — |
| PT_LAMP | — |
| PT_NOTG | — |
| PT_ORG | — |
| PT_RUST | — |
| PT_XORG | — |

## По элементам

| Элемент | Вердикт | Эталон видит | Мы видим | Потеряно | Добавлено |
|---|---|---|---|---|---|
| PT_ACEL | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_ACID | ПРОБЕЛЫ (частично) | CAUS, CLNE, FIRE, FOG, GLAS, GUNP, H2, LITH, LRBD, NITR, PCLN, PLEX, RBDM, RIME, WTRV | CAUS, CLNE, FIRE, FOG, GUNP, H2, LITH, LRBD, NITR, PCLN, PLEX, RBDM, RIME, WTRV | GLAS | — |
| PT_AMTR | ПАРИТЕТ РЕАКЦИЙ | BHOL, CLNE, DMND, NBHL, PCLN, PHOT, PRTI, PRTO, VOID | BHOL, CLNE, DMND, NBHL, PCLN, PHOT, PRTI, PRTO, VOID | — | — |
| PT_ANAR | ПАРИТЕТ РЕАКЦИЙ | CFLM | CFLM | — | — |
| PT_ANDG | ТОЛЬКО У НАС | — | — | — | — |
| PT_ARAY | ПРОБЕЛЫ | BRAY, FILT, INST, INWR, PSCN, SPRK, STOR, SWCH, WIFI | — | BRAY, FILT, INST, INWR, PSCN, SPRK, STOR, SWCH, WIFI | — |
| PT_BANG | ПРОБЕЛЫ | EMBR, FIRE, LIGH, PLSM, SMKE, SPRK | FIRE | EMBR, LIGH, PLSM, SMKE, SPRK | — |
| PT_BASE | ПАРИТЕТ РЕАКЦИЙ | ACID, BCOL, BMTL, BOYL, BRMT, CAUS, CBNW, CLNE, DSTW, GEL, GOO, GUNP, ICEI, LAVA, MERC, OIL, PCLN, ROCK, SALT, SLTW, SNOW, SOAP, SPRK, WATR | ACID, BCOL, BMTL, BOYL, BRMT, CAUS, CBNW, CLNE, DSTW, GEL, GOO, GUNP, ICEI, LAVA, MERC, OIL, PCLN, ROCK, SALT, SLTW, SNOW, SOAP, SPRK, WATR | — | — |
| PT_BCLN | ПРОБЕЛЫ | CLNE, LAVA, LIFE, LIGH, PBCN, PCLN, STKM, STKM2 | — | CLNE, LAVA, LIFE, LIGH, PBCN, PCLN, STKM, STKM2 | — |
| PT_BCOL | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_BGLA | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_BHOL | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_BIZR | ПАРИТЕТ РЕАКЦИЙ | BIZRG, BIZRS | BIZRG, BIZRS | — | — |
| PT_BIZRG | ПАРИТЕТ (нет реакций) | BIZR | BIZR | — | — |
| PT_BIZRS | ПАРИТЕТ (нет реакций) | BIZR | BIZR | — | — |
| PT_BMTL | ПАРИТЕТ РЕАКЦИЙ | BRMT, IRON, LAVA, METL | BRMT, IRON, LAVA, METL | — | — |
| PT_BOMB | ПРОБЕЛЫ | BCLN, CLNE, DMND, EMBR, PCLN, VIBR | — | BCLN, CLNE, DMND, EMBR, PCLN, VIBR | — |
| PT_BOYL | РАСХОЖДЕНИЕ | FOG, O2, WATR | FIRE, LRBD, RBDM, SLTW, WATR | FOG, O2 | FIRE, LRBD, RBDM, SLTW |
| PT_BRAY | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_BRCK | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_BREC | ПРОБЕЛЫ | EXOT | — | EXOT | — |
| PT_BRMT | НАШИ РАСШИРЕНИЯ | BREC, THRM | BREC, LAVA, THRM | — | LAVA |
| PT_BTRY | ПРОБЕЛЫ | INSL, INWR, NTCT, PLSM, PTCT, RSSS, SLTW, SPRK, WATR | PLSM | INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — |
| PT_BVBR | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_C5 | РАСХОЖДЕНИЕ | CFLM, PHOT | FIRE | CFLM, PHOT | FIRE |
| PT_CAUS | ПРОБЕЛЫ (частично) | ACID, CLNE, FOG, GAS, GLAS, PCLN, RFGL, RFRG, RIME | ACID, CLNE, FOG, GAS, PCLN, RFGL, RFRG, RIME | GLAS | — |
| PT_CBNW | ПРОБЕЛЫ | CO2, DMND, FIRE, GLAS, ICEI, LRBD, RBDM, WATR, WTRV | ICEI, WTRV | CO2, DMND, FIRE, GLAS, LRBD, RBDM, WATR | — |
| PT_CFLM | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_CLNE | ПРОБЕЛЫ | BCLN, LAVA, LIFE, LIGH, PBCN, PCLN, STKM, STKM2 | — | BCLN, LAVA, LIFE, LIGH, PBCN, PCLN, STKM, STKM2 | — |
| PT_CLST | РАСХОЖДЕНИЕ | BANG, LAVA, NITR, PSTS, WATR | FIRE | BANG, LAVA, NITR, PSTS, WATR | FIRE |
| PT_CNCT | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_CO2 | ПАРИТЕТ РЕАКЦИЙ | CBNW, DRIC, DSTW, ELEC, FIRE, NEUT, O2, WATR | CBNW, DRIC, DSTW, ELEC, FIRE, NEUT, O2, WATR | — | — |
| PT_COAL | ПРОБЕЛЫ | BCOL, FIRE | — | BCOL, FIRE | — |
| PT_CONV | ПРОБЕЛЫ | BCLN, CLNE, DMND, LIFE, PBCN, PCLN, STKM, STKM2 | — | BCLN, CLNE, DMND, LIFE, PBCN, PCLN, STKM, STKM2 | — |
| PT_CRAY | ПРОБЕЛЫ | DMND, FILT, INST, INWR, METL, PSCN, SPRK | — | DMND, FILT, INST, INWR, METL, PSCN, SPRK | — |
| PT_CRMC | НАШИ РАСШИРЕНИЯ | CLST | CLST, LAVA | — | LAVA |
| PT_DCEL | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_DESL | ПАРИТЕТ (нет реакций) | FIRE | FIRE | — | — |
| PT_DEST | ПАРИТЕТ РЕАКЦИЙ | BCLN, CLNE, DEUT, DMND, INSL, NEUT, PBCN, PCLN, PLSM, PLUT | BCLN, CLNE, DEUT, DMND, INSL, NEUT, PBCN, PCLN, PLSM, PLUT | — | — |
| PT_DEUT | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_DLAY | ПРОБЕЛЫ | INSL, NSCN, PSCN, RSSS, SPRK | — | INSL, NSCN, PSCN, RSSS, SPRK | — |
| PT_DMG | ПАРИТЕТ РЕАКЦИЙ | BCLN, BCOL, BGLA, BMTL, BRMT, CLNE, COAL, DMND, EMBR, GLAS, PCLN, PQRT, QRTZ, SAWD, TUNG, WOOD | BCLN, BCOL, BGLA, BMTL, BRMT, CLNE, COAL, DMND, EMBR, GLAS, PCLN, PQRT, QRTZ, SAWD, TUNG, WOOD | — | — |
| PT_DMND | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_DRAY | ПРОБЕЛЫ | FIGH, INWR, LIFE, METL, PSCN, SPRK, STKM, STKM2 | — | FIGH, INWR, LIFE, METL, PSCN, SPRK, STKM, STKM2 | — |
| PT_DRIC | ПАРИТЕТ (нет реакций) | CO2 | CO2 | — | — |
| PT_DSTW | ПРОБЕЛЫ | BASE, FIRE, ICEI, LRBD, RBDM, SALT, SLTW, SMKE, WATR, WTRV | ICEI, WTRV | BASE, FIRE, LRBD, RBDM, SALT, SLTW, SMKE, WATR | — |
| PT_DTEC | ПРОБЕЛЫ | BIZR, BIZRG, BIZRS, BRAY, FILT, INSL, INWR, LIFE, NTCT, PHOT, PTCT, RSSS, SLTW, SPRK, WATR | — | BIZR, BIZRG, BIZRS, BRAY, FILT, INSL, INWR, LIFE, NTCT, PHOT, PTCT, RSSS, SLTW, SPRK, WATR | — |
| PT_DUST | НАШИ РАСШИРЕНИЯ | — | FIRE | — | FIRE |
| PT_DYST | ПАРИТЕТ (нет реакций) | DUST | DUST | — | — |
| PT_E116 | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_ELEC | ПАРИТЕТ РЕАКЦИЙ | CBNW, DEUT, DSTW, EMBR, EXOT, GLAS, H2, LCRY, NBLE, NEUT, O2, PROT, RSST, SLTW, SPRK, WATR | CBNW, DEUT, DSTW, EMBR, EXOT, GLAS, H2, LCRY, NBLE, NEUT, O2, PROT, RSST, SLTW, SPRK, WATR | — | — |
| PT_EMBR | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_EMP | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_ETRD | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_EXOT | ПРОБЕЛЫ | BREC, CFLM, CLNE, DMND, GOLD, LAVA, NBHL, PCLN, PROT, PRTI, PRTO, TTAN, VIBR, VOID, WARP | — | BREC, CFLM, CLNE, DMND, GOLD, LAVA, NBHL, PCLN, PROT, PRTI, PRTO, TTAN, VIBR, VOID, WARP | — |
| PT_FIGH | ПРОБЕЛЫ | FIRE, LIGH, NEUT | FIRE | LIGH, NEUT | — |
| PT_FILT | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_FIRE | РАСХОЖДЕНИЕ | BCOL, BMTL, BRMT, CLST, CNCT, COAL, CRMC, GLAS, GOLD, HEAC, INSL, IRON, LAVA, LITH, LRBD, METL, NBLE, NSCN, O2, PHOT, PLSM, PLUT, PQRT, PSCN, PTNM, QRTZ, RBDM, ROCK, SALT, SAND, SLCN, SMKE, SPNG, SPRK, STNE, THRM, TTAN, TUNG, URAN, WTRV | CO2, COAL, PLSM, SMKE, WATR, WTRV | BCOL, BMTL, BRMT, CLST, CNCT, CRMC, GLAS, GOLD, HEAC, INSL, IRON, LAVA, LITH, LRBD, METL, NBLE, NSCN, O2, PHOT, PLUT, PQRT, PSCN, PTNM, QRTZ, RBDM, ROCK, SALT, SAND, SLCN, SPNG, SPRK, STNE, THRM, TTAN, TUNG, URAN | CO2, WATR |
| PT_FIRW | ПРОБЕЛЫ | EMBR, FIRE, PLSM, THDR | — | EMBR, FIRE, PLSM, THDR | — |
| PT_FOG | ПРОБЕЛЫ | BCLN, CLNE, DSTW, GAS, PBCN, PCLN, RIME, SPRK, WTRV | WTRV | BCLN, CLNE, DSTW, GAS, PBCN, PCLN, RIME, SPRK | — |
| PT_FRAY | ПРОБЕЛЫ | SPRK | — | SPRK | — |
| PT_FRME | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_FRZW | ПРОБЕЛЫ (частично) | ICEI, WATR | ICEI | WATR | — |
| PT_FRZZ | ПРОБЕЛЫ (частично) | FRZW, ICEI, WATR | FRZW, ICEI | WATR | — |
| PT_FSEP | ПРОБЕЛЫ | PLSM, SPRK | — | PLSM, SPRK | — |
| PT_FUSE | ПРОБЕЛЫ | FSEP, PLSM, SPRK | — | FSEP, PLSM, SPRK | — |
| PT_FWRK | ПРОБЕЛЫ | DUST, EMBR | — | DUST, EMBR | — |
| PT_GAS | НАШИ РАСШИРЕНИЯ | FIRE | FIRE, OIL | — | OIL |
| PT_GBMB | ПРОБЕЛЫ | BOMB, CLNE, DMND, PCLN | — | BOMB, CLNE, DMND, PCLN | — |
| PT_GEL | ПРОБЕЛЫ | BASE, CBNW, CLST, CO2, DSTW, FRZW, GOO, PSTE, SALT, SLTW, SPNG, WATR | — | BASE, CBNW, CLST, CO2, DSTW, FRZW, GOO, PSTE, SALT, SLTW, SPNG, WATR | — |
| PT_GENR | ТОЛЬКО У НАС | — | — | — | — |
| PT_GLAS | ПАРИТЕТ РЕАКЦИЙ | BGLA, LAVA, LNTG | BGLA, LAVA, LNTG | — | — |
| PT_GLOW | ПРОБЕЛЫ | DEUT, GEL, RSST, WATR | — | DEUT, GEL, RSST, WATR | — |
| PT_GOLD | ПАРИТЕТ РЕАКЦИЙ | BMTL, IRON, LAVA, NEUT, SPRK | BMTL, IRON, LAVA, NEUT, SPRK | — | — |
| PT_GOL_2X2 | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_34 | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_AMOE | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_ASIM | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_BRAN | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_COAG | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_DANI | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_DMOE | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_FRG2 | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_FROG | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_GNAR | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_GOL | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_HLIF | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_LLIF | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_LOTE | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_MAZE | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_MOVE | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_MYST | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_PGOL | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_REPL | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_SEED | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_STAN | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_STAR | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOL_WALL | GOL-тип (ядро эталона) | — | — | — | — |
| PT_GOO | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_GPMP | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_GRAV | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_GRVT | ПРОБЕЛЫ | RSSS | — | RSSS | — |
| PT_GUNP | ПАРИТЕТ (нет реакций) | FIRE | FIRE | — | — |
| PT_H2 | ПАРИТЕТ РЕАКЦИЙ | BMTL, DESL, ELEC, FIRE, LAVA, NBLE, NEUT, OIL, PHOT, PLSM, WATR | BMTL, DESL, ELEC, FIRE, LAVA, NBLE, NEUT, OIL, PHOT, PLSM, WATR | — | — |
| PT_HEAC | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_HSWC | ПРОБЕЛЫ | FILT | — | FILT | — |
| PT_ICEI | НАШИ РАСШИРЕНИЯ | FRZW, FRZZ, SALT, SLTW | FRZW, FRZZ, SALT, SLTW, WATR | — | WATR |
| PT_IGNT | ПРОБЕЛЫ | EMBR, FIRE, LIGH, PLSM, SPRK | FIRE | EMBR, LIGH, PLSM, SPRK | — |
| PT_INSL | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_INST | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_INVIS | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_INWR | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_IRON | ПАРИТЕТ РЕАКЦИЙ | BMTL, LAVA, LO2, O2, SALT, SLTW, WATR | BMTL, LAVA, LO2, O2, SALT, SLTW, WATR | — | — |
| PT_ISOZ | ПРОБЕЛЫ (частично) | ISZS, PHOT | ISZS | PHOT | — |
| PT_ISZS | ПРОБЕЛЫ (частично) | ISOZ, PHOT | ISOZ | PHOT | — |
| PT_LAMP | ТОЛЬКО У НАС | — | — | — | — |
| PT_LAVA | НАШИ РАСШИРЕНИЯ | — | BCOL, BMTL, BRMT, CLST, CNCT, COAL, CRMC, GLAS, GOLD, HEAC, IRON, LITH, METL, NSCN, O2, PLUT, PQRT, PSCN, PTNM, QRTZ, ROCK, SALT, SAND, SLCN, STNE, TTAN, TUNG, URAN, WATR, WTRV | — | BCOL, BMTL, BRMT, CLST, CNCT, COAL, CRMC, GLAS, GOLD, HEAC, IRON, LITH, METL, NSCN, O2, PLUT, PQRT, PSCN, PTNM, QRTZ, ROCK, SALT, SAND, SLCN, STNE, TTAN, TUNG, URAN, WATR, WTRV |
| PT_LCRY | ПАРИТЕТ РЕАКЦИЙ | BGLA | BGLA | — | — |
| PT_LDTC | ПРОБЕЛЫ | FILT, LIFE, SPRK | — | FILT, LIFE, SPRK | — |
| PT_LIFE | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_LIGH | ПРОБЕЛЫ (частично) | BCOL, CLNE, COAL, DEUT, DMND, FIRE, HEAC, LAVA, NEUT, PLUT, SPNG, SPRK, STKM, STKM2, TESC, THDR | BCOL, CLNE, COAL, DEUT, DMND, FIRE, HEAC, LAVA, NEUT, PLUT, SPNG, STKM, STKM2, TESC, THDR | SPRK | — |
| PT_LITH | ПАРИТЕТ РЕАКЦИЙ | CBNW, CO2, DSTW, FIRE, GLAS, H2, INSL, LAVA, NSCN, O2, PLSM, PSCN, RSSS, SLTW, SPRK, WATR, WTRV | CBNW, CO2, DSTW, FIRE, GLAS, H2, INSL, LAVA, NSCN, O2, PLSM, PSCN, RSSS, SLTW, SPRK, WATR, WTRV | — | — |
| PT_LNTG | ПАРИТЕТ (нет реакций) | NICE | NICE | — | — |
| PT_LO2 | ПАРИТЕТ (нет реакций) | O2 | O2 | — | — |
| PT_LOLZ | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_LOVE | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_LRBD | НАШИ РАСШИРЕНИЯ | FIRE, RBDM | BANG, C5, CFLM, CLST, FIRE, NITR, PSTS, RBDM, WATR | — | BANG, C5, CFLM, CLST, NITR, PSTS, WATR |
| PT_LSNS | ПРОБЕЛЫ | FILT, INSL, INWR, METL, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — | FILT, INSL, INWR, METL, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — |
| PT_MERC | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_METL | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_MORT | ПРОБЕЛЫ | SMKE | — | SMKE | — |
| PT_MWAX | ПАРИТЕТ (нет реакций) | FIRE, WAX | FIRE, WAX | — | — |
| PT_NBHL | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_NBLE | ПАРИТЕТ РЕАКЦИЙ | CO2, ELEC, NEUT, PHOT, PLSM | CO2, ELEC, NEUT, PHOT, PLSM | — | — |
| PT_NEUT | ПРОБЕЛЫ (частично) | ACID, BASE, BCOL, CAUS, COAL, DESL, DEUT, DSTW, DUST, DYST, EXOT, FWRK, GAS, GOO, GUNP, ICEI, ISOZ, LAVA, LRBD, NITR, OIL, PLEX, PLNT, PLUT, RFRG, RSSS, RSST, SAWD, SEED, SNOW, TTAN, URAN, WATR, WOOD, YEST | ACID, BASE, BCOL, CAUS, COAL, DESL, DEUT, DSTW, DUST, DYST, EXOT, FWRK, GAS, GOO, GUNP, ISOZ, LRBD, NITR, OIL, PLEX, PLNT, PLUT, RFRG, RSSS, RSST, SAWD, SEED, TTAN, URAN, WATR, WOOD, YEST | ICEI, LAVA, SNOW | — |
| PT_NICE | ПАРИТЕТ (нет реакций) | LNTG | LNTG | — | — |
| PT_NITR | ПАРИТЕТ (нет реакций) | FIRE | FIRE | — | — |
| PT_NOTG | ТОЛЬКО У НАС | — | — | — | — |
| PT_NSCN | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_NTCT | ПАРИТЕТ РЕАКЦИЙ | LAVA | LAVA | — | — |
| PT_NWHL | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_O2 | ПРОБЕЛЫ | BRMT, FIRE, GRVT, LO2, NEUT, PHOT, PLSM | FIRE, LO2, PLSM | BRMT, GRVT, NEUT, PHOT | — |
| PT_OIL | НАШИ РАСШИРЕНИЯ | GAS | GAS, WATR | — | WATR |
| PT_ORG | ТОЛЬКО У НАС | — | — | — | — |
| PT_PBCN | ПРОБЕЛЫ | BCLN, CLNE, LAVA, LIFE, LIGH, NSCN, PCLN, PHOT, PSCN, SPRK, STKM, STKM2 | — | BCLN, CLNE, LAVA, LIFE, LIGH, NSCN, PCLN, PHOT, PSCN, SPRK, STKM, STKM2 | — |
| PT_PCLN | ПРОБЕЛЫ | BCLN, CLNE, LAVA, LIFE, LIGH, NSCN, PBCN, PHOT, PSCN, SPRK, STKM, STKM2 | — | BCLN, CLNE, LAVA, LIFE, LIGH, NSCN, PBCN, PHOT, PSCN, SPRK, STKM, STKM2 | — |
| PT_PHOT | ПРОБЕЛЫ | BGLA, FILT, ISOZ, ISZS, PQRT, QRTZ, RSSS, RSST | — | BGLA, FILT, ISOZ, ISZS, PQRT, QRTZ, RSSS, RSST | — |
| PT_PIPE | ПРОБЕЛЫ | BRCK, HEAC, PPIP, SOAP, STOR | — | BRCK, HEAC, PPIP, SOAP, STOR | — |
| PT_PLEX | ПАРИТЕТ (нет реакций) | FIRE | FIRE | — | — |
| PT_PLNT | ПРОБЕЛЫ | CO2, FIRE, GOO, LAVA, O2, SEED, SMKE, VINE, WATR, WOOD | FIRE | CO2, GOO, LAVA, O2, SEED, SMKE, VINE, WATR, WOOD | — |
| PT_PLSM | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_PLUT | ПАРИТЕТ РЕАКЦИЙ | NEUT | NEUT | — | — |
| PT_POLO | ПРОБЕЛЫ | LAVA, NEUT, PLUT, PROT | LAVA | NEUT, PLUT, PROT | — |
| PT_PPIP | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_PQRT | НАШИ РАСШИРЕНИЯ | LAVA | LAVA, QRTZ, SLTW | — | QRTZ, SLTW |
| PT_PROT | РАСХОЖДЕНИЕ | AMTR, BANG, CO2, DEUT, EXOT, FIRE, LCRY, NBLE, O2, PHOT, PLSM, PLUT, POLO, RSSS, SEED, SING, SPRK, TUNG, URAN, WIFI | BANG, C5, CLST, DEUT, EXOT, FIRE, FIRW, FWRK, GUNP, LCRY, LRBD, NITR, PHOT, PLEX, RBDM, RSSS, SEED, SPRK, WIFI | AMTR, CO2, NBLE, O2, PLSM, PLUT, POLO, SING, TUNG, URAN | C5, CLST, FIRW, FWRK, GUNP, LRBD, NITR, PLEX, RBDM |
| PT_PRTI | ПРОБЕЛЫ | FIGH, SOAP, SPRK, STKM, STKM2, STOR | — | FIGH, SOAP, SPRK, STKM, STKM2, STOR | — |
| PT_PRTO | ПРОБЕЛЫ | FIGH, SPRK, STKM, STKM2 | — | FIGH, SPRK, STKM, STKM2 | — |
| PT_PSCN | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_PSNS | ПРОБЕЛЫ | FILT, INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — | FILT, INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — |
| PT_PSTE | ПАРИТЕТ (нет реакций) | BRCK | BRCK | — | — |
| PT_PSTN | ПРОБЕЛЫ | PSCN, SPRK | — | PSCN, SPRK | — |
| PT_PSTS | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_PTCT | ПАРИТЕТ РЕАКЦИЙ | LAVA | LAVA | — | — |
| PT_PTNM | РАСХОЖДЕНИЕ | BIZR, BREC, CO2, EXOT, GAS, H2, INSL, ISOZ, ISZS, LAVA, PHOT, PLUT, RSST, SHLD1, SHLD2, SHLD3, SHLD4, SMKE, SPRK, WTRV | BCOL, BIZR, BREC, CO2, DESL, DSTW, ELEC, EXOT, GAS, H2, INSL, ISOZ, ISZS, LAVA, NBLE, NEUT, O2, OIL, PHOT, PLUT, RSST, SHLD1, SHLD2, SHLD3, SMKE, SPRK, WATR, WTRV | SHLD4 | BCOL, DESL, DSTW, ELEC, NBLE, NEUT, O2, OIL, WATR |
| PT_PUMP | ПРОБЕЛЫ | FILT | — | FILT | — |
| PT_PVOD | ПРОБЕЛЫ | NSCN, PSCN, SPRK | — | NSCN, PSCN, SPRK | — |
| PT_QRTZ | ПРОБЕЛЫ | LAVA, PQRT, SLTW | LAVA | PQRT, SLTW | — |
| PT_RBDM | ПАРИТЕТ (нет реакций) | LRBD | LRBD | — | — |
| PT_RFGL | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_RFRG | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_RIME | ПРОБЕЛЫ | DSTW, FOG, GAS, SPRK | — | DSTW, FOG, GAS, SPRK | — |
| PT_ROCK | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_RPEL | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_RSSS | ПРОБЕЛЫ | BCLN, CLNE, PBCN, PCLN | — | BCLN, CLNE, PBCN, PCLN | — |
| PT_RSST | ПРОБЕЛЫ | BCLN, BCOL, CLNE, FIRW, FSEP, GUNP, PBCN, PCLN | — | BCLN, BCOL, CLNE, FIRW, FSEP, GUNP, PBCN, PCLN | — |
| PT_RUST | ТОЛЬКО У НАС | — | — | — | — |
| PT_SALT | НАШИ РАСШИРЕНИЯ | LAVA | LAVA, SLTW, WATR | — | SLTW, WATR |
| PT_SAND | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_SAWD | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_SEED | ПРОБЕЛЫ | CBNW, DEUT, DSTW, FIRE, MWAX, PLNT, SAND, SLTW, SPNG, WATR | FIRE | CBNW, DEUT, DSTW, MWAX, PLNT, SAND, SLTW, SPNG, WATR | — |
| PT_SHLD1 | ПРОБЕЛЫ | SHLD2, SHLD3, SPRK | — | SHLD2, SHLD3, SPRK | — |
| PT_SHLD2 | ПРОБЕЛЫ | SHLD1, SHLD3, SHLD4, SPRK | — | SHLD1, SHLD3, SHLD4, SPRK | — |
| PT_SHLD3 | ПРОБЕЛЫ | SHLD1, SHLD2, SHLD4, SPRK | — | SHLD1, SHLD2, SHLD4, SPRK | — |
| PT_SHLD4 | ПРОБЕЛЫ | SHLD1, SHLD2, SHLD3, SPRK | — | SHLD1, SHLD2, SHLD3, SPRK | — |
| PT_SING | ПРОБЕЛЫ | DMND, ELEC, NEUT, PHOT | — | DMND, ELEC, NEUT, PHOT | — |
| PT_SLCN | ПАРИТЕТ РЕАКЦИЙ | LAVA, SPRK | LAVA, SPRK | — | — |
| PT_SLTW | НАШИ РАСШИРЕНИЯ | FIRE, ICEI, LRBD, PLNT, RBDM, SALT, WATR | FIRE, ICEI, LRBD, PLNT, RBDM, SALT, WATR, WTRV | — | WTRV |
| PT_SMKE | ПАРИТЕТ (нет реакций) | FIRE | FIRE | — | — |
| PT_SNOW | НАШИ РАСШИРЕНИЯ | FRZW, SALT, SLTW | FRZW, SALT, SLTW, WATR | — | WATR |
| PT_SOAP | ПРОБЕЛЫ | GLAS, OIL | — | GLAS, OIL | — |
| PT_SPAWN | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_SPAWN2 | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_SPNG | ПРОБЕЛЫ | CBNW, CLST, CO2, DSTW, FIRE, FRZW, PSTE, SALT, SLTW, WATR, WTRV | FIRE | CBNW, CLST, CO2, DSTW, FRZW, PSTE, SALT, SLTW, WATR, WTRV | — |
| PT_SPRK | РАСХОЖДЕНИЕ | BMTL, BRMT, DSTW, EMP, ETRD, GPMP, H2, HSWC, INSL, INST, INWR, IRON, LCRY, LIGH, LRBD, METL, NBLE, NSCN, NTCT, O2, PBCN, PLSM, PPIP, PSCN, PTCT, PUMP, QRTZ, RBDM, RSSS, RSST, SLTW, SWCH, TESC, TUNG, WATR | DESL, FIRE | BMTL, BRMT, DSTW, EMP, ETRD, GPMP, H2, HSWC, INSL, INST, INWR, IRON, LCRY, LIGH, LRBD, METL, NBLE, NSCN, NTCT, O2, PBCN, PLSM, PPIP, PSCN, PTCT, PUMP, QRTZ, RBDM, RSSS, RSST, SLTW, SWCH, TESC, TUNG, WATR | DESL, FIRE |
| PT_STKM | ПАРИТЕТ РЕАКЦИЙ | FIRE | FIRE | — | — |
| PT_STKM2 | ПАРИТЕТ РЕАКЦИЙ | FIRE | FIRE | — | — |
| PT_STNE | ПАРИТЕТ (нет реакций) | LAVA | LAVA | — | — |
| PT_STOR | ПРОБЕЛЫ | PSCN, SOAP, SPRK | — | PSCN, SOAP, SPRK | — |
| PT_SWCH | ПРОБЕЛЫ | INSL, NSCN, PSCN, RSSS, SPRK | — | INSL, NSCN, PSCN, RSSS, SPRK | — |
| PT_TESC | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_THDR | ПРОБЕЛЫ (частично) | CLNE, DMND, FIRE, SLTW, SPRK, WATR | FIRE, SLTW, SPRK, WATR | CLNE, DMND | — |
| PT_THRM | НАШИ РАСШИРЕНИЯ | — | BMTL, FIRE, LAVA, PLSM | — | BMTL, FIRE, LAVA, PLSM |
| PT_TRON | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_TSNS | ПРОБЕЛЫ | FILT, INSL, INWR, METL, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — | FILT, INSL, INWR, METL, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — |
| PT_TTAN | ПАРИТЕТ РЕАКЦИЙ | LAVA | LAVA | — | — |
| PT_TUNG | ПАРИТЕТ РЕАКЦИЙ | BRMT, FIRE, LAVA, O2 | BRMT, FIRE, LAVA, O2 | — | — |
| PT_URAN | ПАРИТЕТ РЕАКЦИЙ | — | — | — | — |
| PT_VIBR | ПРОБЕЛЫ | ANAR, BREC, BVBR, CFLM, ELEC, EXOT, PHOT, SPRK | — | ANAR, BREC, BVBR, CFLM, ELEC, EXOT, PHOT, SPRK | — |
| PT_VINE | ПРОБЕЛЫ (частично) | FIRE, PLNT | FIRE | PLNT | — |
| PT_VIRS | ПРОБЕЛЫ | BASE, DMND, PLSM, PROT, SOAP, VRSG, VRSS | VRSG, VRSS | BASE, DMND, PLSM, PROT, SOAP | — |
| PT_VOID | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_VRSG | ПАРИТЕТ (нет реакций) | VIRS | VIRS | — | — |
| PT_VRSS | ПАРИТЕТ (нет реакций) | VIRS | VIRS | — | — |
| PT_VSNS | ПРОБЕЛЫ | FILT, INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — | FILT, INSL, INWR, NTCT, PTCT, RSSS, SLTW, SPRK, WATR | — |
| PT_WARP | ПРОБЕЛЫ | BCLN, CLNE, DMND, ELEC, PCLN, STKM, STKM2 | — | BCLN, CLNE, DMND, ELEC, PCLN, STKM, STKM2 | — |
| PT_WATR | ПРОБЕЛЫ (частично) | FIRE, ICEI, LRBD, RBDM, ROCK, SALT, SAND, SLTW, STNE, WTRV | FIRE, ICEI, LRBD, RBDM, SLTW, WTRV | ROCK, SALT, SAND, STNE | — |
| PT_WAX | НАШИ РАСШИРЕНИЯ | MWAX | BCOL, COAL, FIRE, MWAX, WOOD | — | BCOL, COAL, FIRE, WOOD |
| PT_WHOL | ПАРИТЕТ (нет реакций) | — | — | — | — |
| PT_WIFI | ПРОБЕЛЫ | INWR, NSCN, PSCN, SPRK | — | INWR, NSCN, PSCN, SPRK | — |
| PT_WIRE | ПРОБЕЛЫ | NSCN, PSCN, SPRK | — | NSCN, PSCN, SPRK | — |
| PT_WL_ABSRB | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_AIR | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_CNDTR | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_CNDTW | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_DTECT | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_EHOLE | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_ENRGY | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_ERASE | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_ERASEALL | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_EWALL | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_FAN | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_GAS | СТЕНА (ядро эталона) | — | FIRE | — | — |
| PT_WL_GRVTY | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_LIQD | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_NOAIR | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_POWDR | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_STASIS | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_STRM | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WL_WALL | СТЕНА (ядро эталона) | — | — | — | — |
| PT_WOOD | ПРОБЕЛЫ (частично) | BCOL, FIRE | FIRE | BCOL | — |
| PT_WTRV | ПРОБЕЛЫ | FIRE, LRBD, RBDM, WATR | WATR | FIRE, LRBD, RBDM | — |
| PT_XORG | ТОЛЬКО У НАС | — | — | — | — |
| PT_YEST | ПАРИТЕТ РЕАКЦИЙ | DYST | DYST | — | — |
