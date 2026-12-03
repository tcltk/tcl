# v18m : le chemin diagnostique ce qu'il lit (::tcl::unsupported::pathprofile)
# Même méthode qu'exprprofile : le profil est tiré de la compilation du
# chemin (CompileIndex) et du type DÉCLARÉ du conteneur. Il dit la forme
# (scalaire, colonne, colonnes, fenêtre, tuple, imbriquée), le rôle de
# chaque pas, le type rendu, ce que la disposition permet (cases à pas et
# décalage fixes, éléments tels quels, rassemblement, par élément), et ce
# que lisent les substitutions ($i, [(…)], [cmd]).
# Le test confronte le profil à la lecture réelle : type, nombre de
# colonnes, erreurs, et rangement (::tcl::unsupported::storage).
type def point {{double}x; {double}y}
type def poly list.point {-compact}polyc
type def obj {{double}x; {double}y; {int(s,32)}k}
type def objs list.obj {-compact}objc

proc P {idx {t {}}} {
    if {$t eq ""} {
        set d [::tcl::unsupported::pathprofile $idx]
    } elseif {[catch {::tcl::unsupported::pathprofile $idx $t} d]} {
        return "ERREUR $d"
    }
    set h [list shape [dict get $d shape] count [dict get $d count]]
    if {[dict exists $d read]} {lappend h read [dict get $d read]}
    if {[dict get $d reads] ne ""} {lappend h reads [dict get $d reads]}
    foreach sb [dict get $d substs] {
        lappend h subst [list [dict get $sb text] [dict get $sb kind] \
            [expr {[dict exists $sb pure] ? "pure [dict get $sb pure]" : ""}]]
    }
    set out [list $h]
    foreach p [dict get $d paths] {
        set l [list [dict get $p path] [dict get $p steps]]
        foreach k {type read step error} {
            if {[dict exists $p $k]} {lappend l $k [dict get $p $k]}
        }
        lappend out $l
    }
    return $out
}
proc show {idx {t {}}} {
    puts "$idx[expr {$t ne {} ? " ($t)" : ""}]"
    foreach x [P $idx $t] {puts "    $x"}
}

puts "== sans type : la forme seule"
foreach idx {3 *.x *.(x,y) 1:end:2 {(0,1)::2} 0.(1,2) *.* 'k' {"tag"}} {
    show $idx
}
puts "== avec le type déclaré"
foreach {idx t} {
    *.x poly        *.x polyc        *.(x,y) polyc     *.(x,y) poly
    3.x polyc       * polyc          1:end:2 list.double
    {(0,1)::2} list.double           *.k objc          *.(y,k) objc
    1:end:3.y polyc  *.* polyc       *.z poly          3.x.y poly
    *.1 objc        2:5.(x,y) polyc
} {
    show $idx $t
}
puts "== substitutions"
foreach {idx t} {
    {$i} poly       {$i.x} polyc     {$i-1} list.double
    {[(($i+1) % $n)].y} polyc        {[expr {$i*2}].x} polyc
    {[lindex $L 0].x} poly           {$a(1)} list.double
    {$i:$j} list.double              {*.$f} polyc
} {
    show $idx $t
}
puts "== erreurs"
foreach idx {{} {$} {[lindex} 1:} {
    puts "[list $idx] : [catch {::tcl::unsupported::pathprofile $idx} m] $m"
}

# --- confrontation à la lecture réelle -----------------------------------
proc reel {V idx} {
    upvar 1 $V v
    set i 3; set j 7; set n 10; set f y; set a(1) 2
    if {[catch {eval "set r \$v($idx)"} r]} {return [list ERREUR $r]}
    return [list OK $r]
}
# type d'une colonne, d'après le profil d'un chemin
proc attendu {p} {
    set t [dict get $p type]
    switch [dict get $p kind] {
        scalar {return $t}
        column {return "list<$t>"}
        default {return ?}
    }
}
set bad 0; set nb 0
proc confronte {V t idx} {
    global bad nb
    upvar 1 $V v
    incr nb
    set pe [catch {::tcl::unsupported::pathprofile $idx $t} d]
    lassign [reel v $idx] st r
    if {$st eq "ERREUR"} {
        # une lecture qui échoue : le profil peut ne pas le savoir (index
        # hors bornes), mais ne doit pas annoncer un type faux
        return
    }
    if {$pe} {incr bad; puts "  profil en erreur, lecture OK : $idx ($t) : $d"; return}
    if {[dict get $d read] eq "error"} {incr bad; puts "  profil erreur, lecture OK : $idx ($t)"; return}
    set paths [dict get $d paths]
    set shape [dict get $d shape]
    # (pas de ?: ici : expr convertirait une liste d'un élément en nombre)
    if {$shape in {scalar column}} {set parts [list $r]} else {set parts $r}
    if {$shape eq "nested" || [llength [dict get $d tree]] != [llength $paths]} {
        # imbriqué : seul le nombre du premier niveau se compare
        if {[llength $r] != [llength [dict get $d tree]] && $shape ne "nested"} {
            incr bad; puts "  nombre : $idx ($t) : [llength $r] / [llength [dict get $d tree]]"
        }
        return
    }
    if {$shape ni {scalar column} && [llength $parts] != [llength $paths]} {
        incr bad; puts "  nombre : $idx ($t) : [llength $parts] / [llength $paths]"; return
    }
    # lindex, pas foreach : foreach rend nus les scalaires simples (règle
    # nue des boucles), lindex garde leur type
    for {set q 0} {$q < [llength $paths]} {incr q} {
        set p [lindex $paths $q]
        set x [lindex $parts $q]
        set a [attendu $p]
        if {![string match {*\?*} $a] && $a ne [type get $x]} {
            incr bad; puts "  type : $idx ($t) : profil $a, lecture [type get $x]"
        }
        # une vue de cases réelle : le profil annonce des cases
        if {[::tcl::unsupported::storage $x] eq "cells view"
                && ![string match cells* [dict get $p read]]
                && ![string match {*cells if the value is compact*} [dict get $p read]]} {
            incr bad; puts "  rangement : $idx ($t) : vue de cases, profil [dict get $p read]"
        }
    }
}
set pts {}
for {set k 0} {$k < 12} {incr k} {lappend pts [list [expr {$k*1.0}] [expr {$k*2.0}]]}
set objl {}
for {set k 0} {$k < 12} {incr k} {lappend objl [list [expr {$k*0.5}] [expr {-$k*1.0}] $k]}
set vals [list \
    poly  [type cast poly $pts]  polyc [type cast polyc $pts] \
    objs  [type cast objs $objl] objc  [type cast objc $objl] \
    list.double [type cast list.double [lseq 0.0 11.0]] \
    list.double [type map {x} [lseq 0 11] {($x*1.0)}]]
puts "== confrontation : cas fixes"
foreach {t v} $vals {
    foreach idx {* *.x *.y *.(x,y) 3.x 0 end 1:end:2.x 2:5 {(0,1)::2} {$i} {$i.x}
            {[(($i+1) % $n)].y} *.k *.(y,k) {$i:$j} *.$f 1:end:3 *.0 *.1} {
        confronte v $t $idx
    }
}
puts "  $nb lectures, $bad écarts"

puts "== confrontation : chemins tirés au hasard"
expr {srand(152)}
proc tire {} {
    set pas {}
    set prem [lindex {* 1:end:2 2:5 0 3 end {$i} {(0,1)::2} 1:end:3} [expr {int(rand()*9)}]]
    lappend pas $prem
    if {rand() < 0.75} {
        lappend pas [lindex {x y k (x,y) (y,k) 0 1 * {$f} z} [expr {int(rand()*10)}]]
    }
    join $pas .
}
set bad 0; set nb 0
for {set q 0} {$q < 400} {incr q} {
    set idx [tire]
    foreach {t v} $vals {confronte v $t $idx}
}
puts "  $nb lectures, $bad écarts"
