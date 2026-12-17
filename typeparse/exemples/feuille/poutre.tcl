# Prédimensionnement et vérification d'une poutre PRS en I (acier), sur une
# feuille Tcl. Unités : N, mm, MPa (N/mm²).
#
# OUTIL D'ÉTUDE, PAS DE DIMENSIONNEMENT : les vérifications reprennent un
# cours (classification EN 1993-1-1 § 5.6, flexion, cisaillement, interaction,
# flèche) pour illustrer le graphe des calculs ; un calcul réglementaire se fait
# avec un logiciel validé, sous la responsabilité d'un ingénieur.
source [file join [file dirname [info script]] feuille.tcl]

proc poutre {s args} {
    # les données (args : nom valeur ... pour changer les valeurs par défaut)
    set d [dict merge {
        fy 275 L 7500 M_els 210e6 r_elu 1.42 coef_sigma 0.6 h_sur_L 0.05
        ratio_tf 15 ratio_tw 37.5 a 5 pas_b 10 gamma_M0 1.0 V_Ed 180e3
        E 210000 w_div 250
    } $args]
    dict with d {}
    $s input fy        $fy        MPa  "limite élastique"
    $s input L         $L         mm   "portée"
    $s input M_els     $M_els     N.mm "moment ELS"
    $s input r_elu     $r_elu     ""   "rapport ELU / ELS"
    $s input coef_sigma $coef_sigma "" "contrainte limite / fy (prédimensionnement)"
    $s input h_sur_L   $h_sur_L   ""   "élancement h / L (entre 1/30 et 1/10)"
    $s input ratio_tf  $ratio_tf  ""   "h / tf (entre 15 et 20)"
    $s input ratio_tw  $ratio_tw  ""   "h / tw (entre 30 et 50)"
    $s input a         $a         mm   "gorge des soudures"
    $s input pas_b     $pas_b     mm   "pas des largeurs disponibles"
    $s input gamma_M0  $gamma_M0  ""   "coefficient partiel"
    $s input V_Ed      $V_Ed      N    "effort tranchant ELU"
    $s input E         $E         MPa  "module d'élasticité"
    $s input w_div     $w_div     ""   "flèche limite L / w_div"

    # 1. prédimensionnement
    $s formula sigma   {$coef_sigma * $fy}                  MPa  "contrainte limite"
    $s formula M_Ed    {$M_els * $r_elu}                    N.mm "moment ELU"
    $s formula Wel_req {$M_Ed / $sigma}                     mm3  "module élastique requis"
    $s formula h       {ceil($L * $h_sur_L / 10.0) * 10}    mm   "hauteur"
    $s formula tf      {ceil($h / $ratio_tf)}               mm   "épaisseur des semelles"
    $s formula tw      {ceil($h / $ratio_tw)}               mm   "épaisseur de l'âme"
    $s formula hw      {$h - 2 * $tf}                       mm   "hauteur de l'âme"
    $s formula Wel_ame {$tw * $hw ** 3 / 12.0 / ($h / 2.0)} mm3  "apport de l'âme"
    $s formula S_req   {($Wel_req - $Wel_ame) / ($h - $tf)} mm2  "aire d'une semelle"
    $s formula b_req   {$S_req / $tf}                       mm   "largeur requise"
    # 2. la section retenue (largeur arrondie vers le haut)
    $s formula b       {ceil($b_req / $pas_b) * $pas_b}     mm   "largeur retenue"
    $s formula A       {2 * $b * $tf + $tw * $hw}           mm2  "aire"
    $s formula Iy      {($b * $h ** 3 - ($b - $tw) * $hw ** 3) / 12.0} mm4 "inertie"
    $s formula Wel     {$Iy / ($h / 2.0)}                   mm3  "module élastique"
    $s formula Wpl     {$b * $tf * ($h - $tf) + $tw * $hw ** 2 / 4.0} mm3 "module plastique"
    $s formula masse   {$A * 7.85e-3}                       kg/m "masse linéique"
    # 3. classification (âme fléchie, console comprimée)
    $s formula eps     {sqrt(235.0 / $fy)}                  ""   "epsilon"
    $s formula ct_ame  {($hw - 2 * $a * sqrt(2)) / $tw}     ""   "c/t de l'âme"
    $s formula cl_ame  {$ct_ame <= 72*$eps ? 1 : $ct_ame <= 83*$eps ? 2 : $ct_ame <= 124*$eps ? 3 : 4} "" "classe de l'âme"
    $s formula ct_sem  {(($b - $tw) / 2.0 - $a * sqrt(2)) / $tf} "" "c/t de la console"
    $s formula cl_sem  {$ct_sem <= 9*$eps ? 1 : $ct_sem <= 10*$eps ? 2 : $ct_sem <= 14*$eps ? 3 : 4} "" "classe de la console"
    $s formula classe  {max($cl_ame, $cl_sem)}              ""   "classe de la section"
    # 4. ELU : flexion, cisaillement, interaction
    $s formula W_res   {$classe <= 2 ? $Wpl : $classe == 3 ? $Wel : 0} mm3 "module de résistance"
    $s formula Mc_Rd   {$W_res * $fy / $gamma_M0}           N.mm "moment résistant"
    $s formula taux_M  {$Mc_Rd > 0 ? $M_Ed / $Mc_Rd : Inf}  ""   "M_Ed / Mc,Rd"
    $s formula Av      {($h - $tf) * $tw}                   mm2  "aire de cisaillement"
    $s formula Vpl_Rd  {$Av * $fy / sqrt(3) / $gamma_M0}    N    "effort tranchant résistant"
    $s formula taux_V  {$V_Ed / $Vpl_Rd}                    ""   "V_Ed / Vpl,Rd"
    $s formula rho     {$V_Ed > 0.5 * $Vpl_Rd ? (2 * $V_Ed / $Vpl_Rd - 1) ** 2 : 0} "" "réduction (interaction)"
    $s formula Mv_Rd   {($Wpl - $rho * $Av ** 2 / (4.0 * $tw)) * $fy / $gamma_M0} N.mm "moment résistant réduit"
    $s formula taux_MV {$classe <= 2 ? $M_Ed / $Mv_Rd : $taux_M} "" "M_Ed / Mv,Rd"
    # 5. ELS : flèche sous charge uniforme équivalente
    $s formula q_els   {8.0 * $M_els / $L ** 2}             N/mm "charge ELS équivalente"
    $s formula w       {5.0 * $q_els * $L ** 4 / (384.0 * $E * $Iy)} mm "flèche"
    $s formula taux_w  {$w / ($L / $w_div)}                 ""   "w / w_lim"
    $s output masse classe taux_M taux_V taux_MV taux_w
}
