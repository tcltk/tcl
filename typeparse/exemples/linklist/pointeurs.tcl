# Une liste chaînée à pointeurs : les cellules sont des variables d'une
# arène (un espace de noms par liste), reliées par des liens var.
#   {&}P(cell.next)        le lien rangé dans next (le pointeur)
#   set P(cell.next) {&}X  rattache next à X
#   set P(cell.next) $v    écrit DANS la cellule visée
catch {type forget plink}
type def plink { "Fin" | { {list}data; {var.plink}next }cell }

namespace eval ::plist {
    variable seq 0
    namespace ensemble create -map {
        new ::plist::New  delete ::plist::Delete  prepend ::plist::Prepend
        insertAfter ::plist::InsertAfter  removeAfter ::plist::RemoveAfter
        walk ::plist::Walk  first ::plist::First
    }
}

# new : une arène, sa sentinelle FIN et sa tête (un lien vers la première
# cellule) ; rend le nom de l'arène.
proc ::plist::New {} {
    variable seq
    set a ::plist::L[incr seq]
    namespace eval $a {
        variable id 0
        set {::plink}FIN Fin
        set {::var.plink}head [namespace current]::FIN
    }
    return $a
}

proc ::plist::Delete {a} { namespace delete $a }

# Cell : une cellule neuve dans l'arène ; rend le lien vers elle.
proc ::plist::Cell {a data next} {
    set n ${a}::c[incr ${a}::id]
    set {::plink}$n [list $data $next]
    return {&}$n
}

# first : le lien vers la première cellule.
proc ::plist::First {a} { set ${a}::head }

# prepend : une ou plusieurs données, en un appel C (type fold -into).
proc ::plist::Prepend {a args} {
    upvar 0 ${a}::head H
    set H [type fold plink/cell next $args $H -into $a]
}

# insertAfter : en temps constant, après la cellule c (un lien).
# (plusieurs données : en un appel C ; rend le lien vers la première)
proc ::plist::InsertAfter {a c args} {
    upvar 0 $c C
    set new [type fold plink/cell next $args {&}C(cell.next) -into $a]
    set C(cell.next) $new
    return $new
}

# removeAfter : la cellule qui suit c est détachée puis libérée.
proc ::plist::RemoveAfter {a c} {
    upvar 0 $c C
    set q {&}C(cell.next)
    upvar 0 $q Q
    if {$Q eq "Fin"} { return -code error "nothing after [string range $c 0 end]" }
    set C(cell.next) {&}Q(cell.next)
    unset Q
}

proc ::plist::Walk {a var body} {
    upvar 1 $var d
    set v [set [set ${a}::head]]
    while {$v ne "Fin"} {   ;# une cellule est courte : la comparer coûte peu
        set d $v(cell.data)
        uplevel 1 $body
        set v $v(cell.next)
    }
}
