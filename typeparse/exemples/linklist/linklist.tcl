# linklist : une liste chaînée en valeur (une cellule = donnée + suite)
catch {type forget linkHead}
catch {type forget linkCell}

type def linkCell {
    "fin" | {
        {dict}data;
        {linkCell}next
    }cell
}

type def linkHead {
    {int}length ?= 0;
    {linkCell}first ?= "fin"
}

namespace eval ::linklist {
    # les noms internes évitent de masquer set, lindex, append dans l'espace
    namespace ensemble create -map {
        new ::linklist::New  prepend ::linklist::Prepend
        append ::linklist::Append  insert ::linklist::Insert
        lindex ::linklist::Index  set ::linklist::Set  walk ::linklist::Walk
    }
}

proc ::linklist::New {{var}name} {
    set {::linkHead}name
}

# Fold : accroche les données (dans l'ordre) devant la queue `tail`.
proc ::linklist::Fold {{list.dict}datas; {linkCell}tail} {
    set c $tail
    foreach d [lreverse $datas] {
        set {linkCell}c [list $d $c]
    }
    return $c
}

# Split : les données des `pos` premières cellules, et la cellule à `pos`.
proc ::linklist::Split {{linkCell}c; {int}pos} {
    set prefix {}
    for {set i 0} {$i < $pos} {incr i} {
        if {c is linkCell/fin} { return -code error "position $pos hors de la liste" }
        lappend prefix $c(cell.data)
        set c $c(cell.next)
    }
    list $prefix $c
}

proc ::linklist::Prepend {{var.linkHead}head; {list.dict}args} {
    set head(first)  [Fold $args $head(first)]
    set head(length) [expr {$head(length) + [llength $args]}]
}

proc ::linklist::Insert {{var.linkHead}head; {int}pos; {list.dict}args} {
    lassign [Split $head(first) $pos] prefix rest
    set head(first)  [Fold [concat $prefix $args] $rest]
    set head(length) [expr {$head(length) + [llength $args]}]
}

proc ::linklist::Append {{var.linkHead}head; {list.dict}args} {
    Insert head $head(length) {*}$args
}

proc ::linklist::Index {{linkHead}head; {int}pos} {
    set c [lindex [Split $head(first) $pos] 1]
    if {c is linkCell/fin} { return -code error "position $pos hors de la liste" }
    return $c(cell.data)
}

proc ::linklist::Set {{var.linkHead}head; {int}pos; {dict}data} {
    lassign [Split $head(first) $pos] prefix rest
    if {rest is linkCell/fin} { return -code error "position $pos hors de la liste" }
    set rest(cell.data) $data
    set head(first) [Fold $prefix $rest]
}

# walk : parcourt les cellules, `var` reçoit chaque donnée.
proc ::linklist::Walk {{linkHead}head; {string}var; {string}body} {
    upvar 1 $var d
    set c $head(first)
    while {!(c is linkCell/fin)} {
        set d $c(cell.data)
        uplevel 1 $body
        set c $c(cell.next)
    }
}
