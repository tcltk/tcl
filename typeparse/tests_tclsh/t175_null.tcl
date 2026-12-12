# null.tcl — NULL et chaîne vide : une note au long cours (10 décembre).
#
# En Tcl tout est chaîne : une colonne NULL et une colonne '' (chaîne vide)
# donnent la même valeur, "". Le code qui relit puis réécrit une ligne
# transforme les NULL en '' (ou l'inverse). Une note {{}null} sur la valeur
# vide garde la différence : le code ordinaire voit "", la couche de base de
# données voit NULL. Rien d'autre n'a à changer.
#
# (Une table simulée en Tcl : le même principe vaut pour une vraie base.)

proc montre {titre script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR : $r" }
    puts [format "  %-46s %s" $titre $r]
}

namespace eval bd {
    variable lignes [dict create]
    # le stockage de la base : NULL rangé à part, comme le ferait le moteur
    dict set lignes 1 {nom Dupont tel {} commentaire {} ville Lyon}
    dict set lignes 1/null {tel}

    # La valeur NULL : une chaîne vide qui porte la note « null ».
    proc nul {} { note set null "" }
    proc estnul {v} { expr {![catch {note get $v null}]} }

    # Lire une ligne : un dict ordinaire, les NULL notés.
    proc lire {id} {
        variable lignes
        set r [dict get $lignes $id]
        foreach c [dict get $lignes $id/null] { dict set r $c [nul] }
        return $r
    }
    # Écrire une ligne : l'ordre SQL qu'enverrait la couche, et le stockage.
    proc ecrire {id ligne} {
        variable lignes
        set sets {}; set nuls {}
        dict for {c v} $ligne {
            if {[estnul $v]} {
                lappend sets "$c = NULL"; lappend nuls $c
            } else {
                lappend sets "$c = '[string map {' ''} $v]'"
            }
        }
        dict set lignes $id [dict map {c v} $ligne {set v}]
        dict set lignes $id/null $nuls
        return "UPDATE personnes SET [join $sets {, }] WHERE id = $id"
    }
}

puts "1. Lire : le code ordinaire voit deux chaînes vides"
set p [bd::lire 1]
montre {dict get $p tel}                    {dict get $p tel}
montre {dict get $p commentaire}            {dict get $p commentaire}
montre {string length, string equal ""}     {list [string length [dict get $p tel]] [string equal [dict get $p tel] ""]}
montre {la couche les distingue}            {list tel [bd::estnul [dict get $p tel]] commentaire [bd::estnul [dict get $p commentaire]]}

puts "\n2. Relire et réécrire sans y toucher : NULL reste NULL, '' reste ''"
montre {bd::ecrire 1 $p}                    {bd::ecrire 1 $p}

puts "\n3. La note suit la valeur dans le code ordinaire"
proc affiche {ligne} {
    # aucune connaissance de la note : du Tcl de tous les jours
    set r {}
    dict for {c v} $ligne { lappend r "$c=[expr {$v eq {} ? {-} : $v}]" }
    join $r " "
}
montre {une procédure qui l'ignore}         {affiche $p}
set copie $p
dict set copie ville Paris
montre {copie modifiée ailleurs, réécrite}  {bd::ecrire 1 $copie}
set l [list [dict get $p tel] x]
montre {rangée dans une liste, relue}       {bd::estnul [lindex $l 0]}

puts "\n4. Une valeur neuve n'est plus NULL : c'est une modification"
dict set copie tel "04 78 00 00 00"
montre {le téléphone renseigné}             {bd::ecrire 1 $copie}
dict set copie tel ""
montre {vidé exprès : une chaîne vide}      {bd::ecrire 1 $copie}
dict set copie tel [bd::nul]
montre {remis à NULL exprès}                {bd::ecrire 1 $copie}

puts "\n5. Ce qui ne garde pas la note : le texte seul"
montre {la valeur écrite dans un fichier}   {
    set f [file tempfile nom]             ;# un fichier temporaire, où que ce soit
    puts $f [dict get $p tel]; close $f
    set f [open $nom]; set v [gets $f]; close $f; file delete $nom
    bd::estnul $v
}
montre {sa forme canonique, elle, l'écrit}  {type canonic [dict get $p tel]}
