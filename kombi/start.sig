# start-up of the simulated car: <million instructions> <signal> <hex>.  Coding values are chosen by hand (not from a real car yet).
# driving modes: Blk3003 byte 4 bit 5 = switch fitted, Blk3000 byte 7 = how long the list stays, Blk300C byte 14 = list (4 = Sport, Comfort, Eco Pro),
# from byte 15 on one byte per mode: mode number, name (1 SPORT+ 2 SPORT 4 COMFORT 5 COMFORT+ 6 ECO PRO), the last three = range gained in Eco Pro
50 Blk3000_Anzeige_Konfiguration_Codierdatengruppe 0000000000000005000000000000000001000000000000000000000000000001
50 Blk3003_FZG_Ausstattung_Codierdatengruppe 77030100600200000000000200000000000000000000000000
100 pGear_GearData 00001000000040000000
110 pGear_GearData 00002000000040000000
130 pGear_GearData 00003100000040000000
50 Blk3004_ERM_Konfiguration_Codierdatengruppe 0000
50 Blk3007_KI_Dimmung_Codierdatengruppe 00
50 Blk3008_PIA_Einheiten_Codierdatengruppe 0000
50 Blk300B_KI_Parameter_Codierdatengruppe 000000000000000000000000000000000000000000000000000000000000000000000000000000000000
50 Blk300C_ECO_FDS_Codierdatengruppe 000000000000000000000000000004514234257600000000000000000000010101
60 pVehicleState_VehicleState 03
60 pVehicleState_EnergyState 00
60 pVehicleState_CommnErrState 00
62 pTerminalState_TerminalState 0f
64 pStNightMode_StNightMode 00
80 CC_ICM_QL_V_VEH 00000000
55 pPiaHudSelection_PiaHudSelection 7fff
55 pPiaKombiSelection_PiaKombiSelection ffff
70 pATempData_ATempData 005a00
300 pHeadUpDisplay_MOST_AdjustHUDState 000000
