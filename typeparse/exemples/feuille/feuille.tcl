# Une feuille de calcul dont l'arène est un objet TclOO.
#
# Chaque case est une variable typée de l'arène (son expression, son unité, sa
# note, et les LIENS vers les cases qu'elle lit : les arcs du graphe) ; sa
# valeur vit à côté, dans un espace où les expressions la lisent par son nom
# ($fy, $h...). Les arcs sont tirés des expressions elles-mêmes ; le recalcul
# suit l'ordre des dépendances ; un cycle est une erreur qui le nomme.
#
# Les unités ne sont ici que des étiquettes : on calcule dans un système
# cohérent (N, mm, MPa = N/mm²), ce qui supprime les conversions dans les
# formules ; les vraies unités typées (kN/cm² × cm³ = kN·cm) demandent une
# algèbre des dimensions que le système de types n'a pas encore.
catch {type forget sheetcell}
type def sheetcell { {string}expr; {string}unit; {string}note; {list.var.sheetcell}uses }

oo::class create Sheet {
    variable order outputs

    constructor {} {
        set order {}            ;# les noms, dans l'ordre de définition
        set outputs {}
        namespace eval [self namespace]::c {}
        namespace eval [self namespace]::v {}
    }

    method C {name} { return [self namespace]::c::$name }
    method Uses {expr} {
        set r {}
        foreach {- n} [regexp -all -inline {\$\{?([A-Za-z_][A-Za-z0-9_]*)} $expr] {
            if {$n ni $r} { lappend r $n }
        }
        return $r
    }

    # input NAME VALUE UNIT ?NOTE? : une donnée
    method input {name value unit {note ""}} {
        set {::sheetcell}[my C $name] [list "" $unit $note {}]
        set [self namespace]::v::$name $value
        if {$name ni $order} { lappend order $name }
        my Recompute
    }
    # formula NAME EXPR UNIT ?NOTE? : une case calculée ; ses arcs = les $noms lus
    method formula {name expr unit {note ""}} {
        set links {}
        foreach n [my Uses $expr] {
            if {![info exists [my C $n]] && $n ne $name} {
                return -code error "formula $name: unknown cell \"$n\""
            }
            lappend links [my Link $n]
        }
        set old [expr {[info exists [my C $name]] ? [set [my C $name]] : ""}]
        set {::sheetcell}[my C $name] [list $expr $unit $note $links]
        if {$name ni $order} { lappend order $name }
        if {[catch {my Recompute} err opts]} {
            if {$old eq ""} { unset [my C $name]; set order [lsearch -all -inline -not -exact $order $name] } \
            else { set [my C $name] $old }
            return -options $opts $err
        }
    }
    method Link {n} { set c [my C $n]; return {&}$c }

    # Order : les formules dans l'ordre des dépendances (Kahn) ; un cycle : erreur
    method Order {} {
        set indeg [dict create]; set users [dict create]
        foreach n $order {
            dict set indeg $n 0
        }
        foreach n $order {
            foreach u [my Deps $n] {
                dict incr indeg $n
                dict lappend users $u $n
            }
        }
        set ready [lmap n $order {expr {[dict get $indeg $n] == 0 ? $n : [continue]}}]
        set out {}
        while {[llength $ready]} {
            set ready [lassign $ready n]
            lappend out $n
            if {[dict exists $users $n]} {
                foreach m [dict get $users $n] {
                    dict incr indeg $m -1
                    if {[dict get $indeg $m] == 0} { lappend ready $m }
                }
            }
        }
        if {[llength $out] < [llength $order]} {
            set cyc [lmap n $order {expr {$n in $out ? [continue] : $n}}]
            return -code error "cycle between cells: [join $cyc {, }]"
        }
        return $out
    }
    # Deps N : les noms des cases que N lit (en suivant ses liens)
    method Deps {n} {
        lmap l [set [my C $n](uses)] { namespace tail $l }
    }
    method Recompute {} {
        set changed {}
        foreach n [my Order] {
            set e [set [my C $n](expr)]
            if {$e eq ""} continue
            set v [namespace eval [self namespace]::v [list ::expr $e]]
            set var [self namespace]::v::$n
            if {![info exists $var] || [set $var] != $v} { lappend changed $n }
            set $var $v
        }
        return $changed
    }

    # set NAME VALUE : changer une donnée ; rend les cases recalculées qui changent
    method set {name value} {
        if {[set [my C $name](expr)] ne ""} { return -code error "$name is a formula" }
        set [self namespace]::v::$name $value
        my Recompute
    }
    method get {name} { set [self namespace]::v::$name }
    method output {args} { lappend outputs {*}$args }

    # show ?NAMES? : nom, valeur, unité, note
    method show {args} {
        if {![llength $args]} { set args $order }
        set r {}
        foreach n $args {
            set v [my get $n]
            if {[string is double -strict $v] && ![string is integer -strict $v]} {
                set v [format %.4g $v]
            }
            lappend r [format "%-12s %12s %-6s %s" $n $v [set [my C $n](unit)] [set [my C $n](note)]]
        }
        join $r \n
    }
    # unused : les cases que rien ne lit et qui ne sont pas des résultats
    method unused {} {
        set read {}
        foreach n $order { lappend read {*}[my Deps $n] }
        lmap n $order { expr {$n in $read || $n in $outputs ? [continue] : $n} }
    }
    # prune : ne garder que ce qui contribue aux résultats (type sweep sur l'arène)
    method prune {} {
        set k [type sweep [self namespace]::c [lmap n $outputs {my Link $n}]]
        set order [lmap n $order { expr {[info exists [my C $n]] ? $n : [continue]} }]
        foreach v [info vars [self namespace]::v::*] {
            if {[namespace tail $v] ni $order} { unset $v }
        }
        return $k
    }
    # dot : le graphe, pour Graphviz (les données en vert, les résultats en gras)
    method dot {} {
        set r [list "digraph feuille {" "  rankdir=LR; node \[shape=box, fontname=Helvetica, fontsize=10\];"]
        foreach n $order {
            set v [my get $n]
            if {[string is double -strict $v] && ![string is integer -strict $v]} { set v [format %.4g $v] }
            set attr [expr {[set [my C $n](expr)] eq "" ? ", style=filled, fillcolor=\"#dff0d8\"" : ""}]
            if {$n in $outputs} { append attr ", penwidth=2" }
            lappend r "  \"$n\" \[label=\"$n\\n$v [set [my C $n](unit)]\"$attr\];"
        }
        foreach n $order {
            foreach u [my Deps $n] { lappend r "  \"$u\" -> \"$n\";" }
        }
        lappend r "}"
        join $r \n
    }
}
