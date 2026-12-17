# aiguillage.tcl — une procédure qui lit les annotations de ses arguments
# pour choisir ce qu'elle fait (TIP 1 § 3.8, 10 décembre).
#
# Une annotation se traite comme une option : la rection du verbe dit
# lesquelles il admet ; la commande elle-même vérifie, argument par
# argument, celles qui ont un sens à cette place (« annot NOM TABLE ») et
# rapporte une annotation illégale. Le manuel de la commande dit laquelle
# vaut pour quel argument.
#
# La grammaire : le verbe (la procédure) régit ses prépositions ({~}motif) et
# ses adverbes ({-detail}verbe). Il les lit par le NOM du paramètre :
# « annot motif » ; « $motif » est un pronom, il rend la valeur sans la
# préposition. « annot » seul rend l'adverbe de l'appel. « annot admit »
# déclare ce que la procédure régit (provisoire) ; le reste est refusé avant
# l'appel.

proc montre {titre script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR : $r" }
    puts [format "  %-44s %s" $titre $r]
}

puts "1. Une préposition sur un argument : la sorte de motif"
#    cherche {~}^a $L    (regexp)      cherche {eq}a1 $L   (égalité)
#    cherche {==}3 $L    (numérique)   cherche a* $L       (glob, par défaut)
proc cherche {motif liste} {
    annot liste {}                      ;# la liste n'en admet aucune
    switch -- [annot motif {~ eq ==}] {
        ~       { lsearch -all -regexp $liste $motif }
        eq      { lsearch -all -exact $liste $motif }
        ==      { set r {}; set i 0
                  foreach e $liste {
                      if {[string is double -strict $e] && $e == $motif} { lappend r $i }
                      incr i }
                  set r }
        ""      { lsearch -all $liste $motif }
    }
}
annot admit cherche {~ eq ==}
set L {apple a1 b22 a333 3.0 3 x}
montre {cherche {~}{^a[0-9]+$} $L}   {cherche {~}{^a[0-9]+$} $L}
montre {cherche {eq}a1 $L}           {cherche {eq}a1 $L}
montre {cherche {==}3 $L}            {cherche {==}3 $L}
montre {cherche a* $L}               {cherche a* $L}
montre {cherche {%}x $L  (hors rection)} {cherche {%}x $L}
montre {cherche a* {~}$L  (mauvaise place)} {cherche a* {~}$L}
montre {cherche {--}a1 $L  ({--} : rien)} {cherche {--}a1 $L}

puts "\n2. Le pronom ne porte pas la préposition ; le relais est écrit"
proc trouve {motif liste} {
    list sans-relais [cherche $motif $liste] \
         relais [cherche "[annot motif]"$motif $liste]
}
annot admit trouve {~ eq ==}
montre {trouve {~}^a $L}             {trouve {~}^a $L}
# une préposition ne se range pas : set range une donnée (13 décembre)
montre {set m {~}^a}                          {set m {~}^a}
# un appel se construit par call, qui garde la tête : eval la rend au verbe
# (17 déc. : list fait des données, elle refuse la marque)
montre {eval [call cherche {~}^a $L]}         {eval [call cherche {~}^a $L]}
montre {eval [list cherche {~}^a $L]}         {eval [list cherche {~}^a $L]}

puts "\n3. Une préposition par argument : des unités"
#    distance {km}1.2 {m}300 {mi}1   -> mètres
proc distance args {
    set total 0.0
    foreach d $args {
        switch -- [annot d] {
            km  { set f 1000.0 }
            m   - "" { set f 1.0 }
            cm  { set f 0.01 }
            mi  { set f 1609.344 }
            default { error "distance : unité {[annot d]} inconnue" }
        }
        set total [expr {$total + $d * $f}]
    }
    format %.1f $total
}
annot admit distance {km m cm mi}
montre {distance {km}1.2 {m}300 {mi}1}  {distance {km}1.2 {m}300 {mi}1}
montre {distance 5 {cm}50}              {distance 5 {cm}50}
montre {distance {yd}3   (hors rection)} {distance {yd}3}

puts "\n4. Un adverbe sur le verbe"
#    {-detail}resume $L : la forme longue
proc resume {liste} {
    set n [llength $liste]
    switch -- [annot] {
        -detail { return "$n éléments : [join $liste {, }]" }
        ""      { return "$n éléments" }
    }
}
annot admit resume {} {-detail}
montre {resume $L}           {resume $L}
montre {{-detail}resume $L}  {{-detail}resume $L}
montre {{-vite}resume $L  (adverbe non régi)} {{-vite}resume $L}

puts "\n5. La citation retransmet : {*}\$args"
proc journal args {
    set tetes [lmap a $args {annot a}]
    list têtes $tetes résultat [distance {*}$args]
}
annot admit journal *
montre {journal {km}1 {m}5}   {journal {km}1 {m}5}

puts "\n6. Sans rection déclarée, la procédure refuse toute préposition"
proc brute {x} { set x }
montre {brute {~}a}           {brute {~}a}
montre {brute {(note)}a  (une note passe)} {brute {(note)}a}
