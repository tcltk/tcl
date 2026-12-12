# effets.tcl -- les arbres d'effet des convolutions (attentrel)
#
# Ce qu'une convolution fait à un actant s'écrit, dans le type de l'actant,
# comme une précondition et une postcondition reliées par \conduit :
#
#   {(Achat(état) eq "créé" \conduit Achat(état) = "demandé")}objet
#
#   avant : une condition (eq ne == != < <= > >= in ni && || !, + - * /)
#   après : des affectations « = », que le moteur applique si le corps ne
#           l'a pas fait, et des conditions, que le corps doit rendre vraies
#   ()    : l'inexistence ; \avant X : la valeur de X avant la convolution
#
#   (\produit X)  = () \conduit X        (\déduit X) = X \conduit ()
#   (\lit X)      = X \conduit X, inchangé
#
# Un chemin X(attr) désigne l'attribut attr de l'actant de classe X (celui
# du champ, ou le seul autre actant de cette classe) ; $a(attr) celui de
# l'actant a ; $a la valeur de l'argument a.
#
# Arbre (listes Tcl) : {num N} {str S} {list L} {var A} {path X attr}
# {apath a attr} {ident X} {absent} {bin OP G D} {not E} {neg E}
# {avant E} {assign CHEMIN E} {un OP E}

namespace eval ::attentrel {
    variable P_t {}
    variable P_i 0
    variable enums		;# type -> ses littéraux (ou {} : pas une énumération)
}

# ======================================================================
# Lecture
# ======================================================================

proc ::attentrel::Lex {t} {
    set toks {}
    set i 0
    set n [string length $t]
    while {$i < $n} {
	set c [string index $t $i]
	if {[string is space $c]} {incr i; continue}
	if {$c eq "\\"} {
	    if {![regexp -start [expr {$i + 1}] {\A\w+} $t w]} {
		error "lone \\ in \"$t\""
	    }
	    lappend toks [list op $w]
	    incr i [expr {1 + [string length $w]}]
	    continue
	}
	if {$c eq "\""} {
	    set j [expr {$i + 1}]
	    set s ""
	    while {$j < $n && [string index $t $j] ne "\""} {
		if {[string index $t $j] eq "\\"} {incr j}
		append s [string index $t $j]
		incr j
	    }
	    if {$j >= $n} {error "unterminated string in \"$t\""}
	    lappend toks [list str $s]
	    set i [expr {$j + 1}]
	    continue
	}
	if {$c eq "\{"} {
	    set d 0
	    for {set j $i} {$j < $n} {incr j} {
		set ch [string index $t $j]
		if {$ch eq "\{"} {incr d} elseif {$ch eq "\}" && [incr d -1] == 0} break
	    }
	    lappend toks [list list [string range $t [expr {$i + 1}] [expr {$j - 1}]]]
	    set i [expr {$j + 1}]
	    continue
	}
	if {[regexp -start $i {\A\d+(?:\.\d+)?(?:[eE][-+]?\d+)?} $t m]} {
	    lappend toks [list num $m]
	    incr i [string length $m]
	    continue
	}
	if {$c eq "\$"} {
	    if {![regexp -start [expr {$i + 1}] {\A(\w+)(?:\((\w+)\))?} $t m x a]} {
		error "bad \$ in \"$t\""
	    }
	    lappend toks [expr {$a ne "" ? [list apath $x $a] : [list var $x]}]
	    incr i [expr {1 + [string length $m]}]
	    continue
	}
	if {[regexp -start $i {\A([\w:]+)\((\w+)\)} $t m x a]} {
	    lappend toks [list path $x $a]
	    incr i [string length $m]
	    continue
	}
	if {[regexp -start $i {\A[\w:]+} $t w]} {
	    lappend toks [expr {$w in {eq ne in ni} ? [list sym $w] : [list ident $w]}]
	    incr i [string length $w]
	    continue
	}
	set ok 0
	foreach o {&& || == != <= >= < > = ! + - * / ( )} {
	    set l [string length $o]
	    if {[string range $t $i [expr {$i + $l - 1}]] eq $o} {
		lappend toks [list sym $o]
		incr i $l
		set ok 1
		break
	    }
	}
	if {!$ok} {error "unexpected \"$c\" in \"$t\""}
    }
    return $toks
}

proc ::attentrel::Lbp {tok} {
    if {[lindex $tok 0] ne "sym"} {return 0}
    switch -- [lindex $tok 1] {
	|| {return 2}
	&& {return 3}
	= {return 4}
	eq - ne - == - != - in - ni {return 5}
	< - <= - > - >= {return 6}
	+ - - {return 7}
	* - / {return 8}
    }
    return 0
}

proc ::attentrel::Next {} {
    variable P_t
    variable P_i
    set t [lindex $P_t $P_i]
    incr P_i
    return $t
}

proc ::attentrel::Peek {} {
    variable P_t
    variable P_i
    lindex $P_t $P_i
}

proc ::attentrel::Expr {rbp} {
    set left [Nud [Next]]
    while 1 {
	set t [Peek]
	if {$t eq "" || [Lbp $t] <= $rbp} break
	Next
	set op [lindex $t 1]
	if {$op eq "="} {
	    if {[lindex $left 0] ni {path apath}} {
		error "only an attribute can be assigned: [Unparse $left] = …"
	    }
	    set left [list assign $left [Expr 4]]
	} else {
	    set left [list bin $op $left [Expr [Lbp $t]]]
	}
    }
    return $left
}

proc ::attentrel::Nud {t} {
    switch -- [lindex $t 0] {
	"" {error "unexpected end"}
	num - str - list - var - apath - path - ident {return $t}
	op {
	    set o [lindex $t 1]
	    switch -- $o {
		avant {return [list avant [Expr 9]]}
		produit - déduit - lit {return [list un $o [Expr 9]]}
	    }
	    error "\\$o is not a prefix operator here"
	}
	sym {
	    switch -- [lindex $t 1] {
		( {
		    if {[Peek] eq {sym )}} {Next; return {absent}}
		    set e [Expr 0]
		    if {[Next] ne {sym )}} {error "missing )"}
		    return $e
		}
		! {return [list not [Expr 9]]}
		- {return [list neg [Expr 9]]}
	    }
	}
    }
    error "unexpected \"[lindex $t 1]\""
}

proc ::attentrel::Parse {toks} {
    variable P_t
    variable P_i
    set P_t $toks
    set P_i 0
    set e [Expr 0]
    if {$P_i < [llength $P_t]} {
	set t [lindex $P_t $P_i]
	if {[lindex $t 0] eq "op"} {
	    error "\\[lindex $t 1] is not an operator here (an effect knows\
		    \\conduit, \\avant, \\produit, \\déduit, \\lit)"
	}
	error "unexpected \"[lindex $t 1]\""
    }
    return $e
}

# un arbre d'effet -> {CLASSE AVANT APRÈS}
#   AVANT : absent | arbre ; APRÈS : absent | same | arbre
proc ::attentrel::Effet {texte} {
    set toks [Lex $texte]
    # les parenthèses qui enveloppent le tout
    while {[lindex $toks 0] eq {sym (} && [lindex $toks end] eq {sym )}
	    && [Fermante $toks 0] == [llength $toks] - 1} {
	set toks [lrange $toks 1 end-1]
    }
    set k -1
    set d 0
    for {set i 0} {$i < [llength $toks]} {incr i} {
	set t [lindex $toks $i]
	if {$t eq {sym (}} {incr d} elseif {$t eq {sym )}} {incr d -1}
	if {$d == 0 && $t eq {op conduit}} {set k $i; break}
    }
    if {$k < 0} {
	set e [Parse $toks]
	if {[lindex $e 0] ne "un" || [lindex $e 2 0] ne "ident"} {
	    error "an effect is \\produit X, \\déduit X, \\lit X, or\
		    BEFORE \\conduit AFTER"
	}
	set cls [lindex $e 2 1]
	switch -- [lindex $e 1] {
	    produit {return [list $cls absent {num 1}]}
	    déduit {return [list $cls {num 1} absent]}
	    lit {return [list $cls {num 1} same]}
	}
    }
    set av [Parse [lrange $toks 0 [expr {$k - 1}]]]
    set ap [Parse [lrange $toks [expr {$k + 1}] end]]
    if {$av eq "absent" && $ap eq "absent"} {error "() \\conduit (): nothing"}
    if {[lindex $av 0] eq "ident" && $av eq $ap} {
	return [list [lindex $av 1] {num 1} same]	;# X \conduit X
    }
    foreach c {av ap} {
	if {[lindex [set $c] 0] eq "ident"} {set $c {num 1}}
	if {[lindex [set $c] 0] eq "un"} {error "\\[lindex [set $c] 1] inside \\conduit"}
    }
    set cls [Premiere [list $av $ap] $texte]
    if {$cls eq ""} {error "no entity named in \"$texte\""}
    return [list $cls $av $ap]
}

# la première classe nommée dans l'effet (la sienne)
proc ::attentrel::Premiere {arbres texte} {
    if {[regexp {([\w:]+)\(\w+\)} $texte -> c] && ![regexp {\$\w+\(} $texte]} {
	return $c
    }
    foreach a $arbres {
	foreach p [Chemins $a] {
	    if {[lindex $p 0] eq "path"} {return [lindex $p 1]}
	}
    }
    if {[regexp {(?:^|[\s(])([[:alpha:]][\w:]*)(?=[\s)]|$)} $texte -> c]
	    && $c ni {eq ne in ni}} {
	return $c
    }
    return ""
}

proc ::attentrel::Fermante {toks i} {
    set d 0
    for {} {$i < [llength $toks]} {incr i} {
	set t [lindex $toks $i]
	if {$t eq {sym (}} {incr d} elseif {$t eq {sym )} && [incr d -1] == 0} {
	    return $i
	}
    }
    return -1
}

# tous les chemins d'un arbre ; avec avant=1, ceux sous \avant seulement
proc ::attentrel::Chemins {a {avant 0} {dedans 0}} {
    switch -- [lindex $a 0] {
	path - apath {return [expr {!$avant || $dedans ? [list $a] : {}}]}
	avant {return [Chemins [lindex $a 1] $avant 1]}
	bin {return [concat [Chemins [lindex $a 2] $avant $dedans] \
		[Chemins [lindex $a 3] $avant $dedans]]}
	assign {return [concat [Chemins [lindex $a 1] $avant $dedans] \
		[Chemins [lindex $a 2] $avant $dedans]]}
	not - neg {return [Chemins [lindex $a 1] $avant $dedans]}
    }
    return {}
}

proc ::attentrel::Unparse {a} {
    switch -- [lindex $a 0] {
	num {return [lindex $a 1]}
	str {return "\"[lindex $a 1]\""}
	list {return "\{[lindex $a 1]\}"}
	var {return "\$[lindex $a 1]"}
	path {return "[lindex $a 1]([lindex $a 2])"}
	apath {return "\$[lindex $a 1]([lindex $a 2])"}
	ident {return [lindex $a 1]}
	absent {return ()}
	same {return =}
	not {return "!([Unparse [lindex $a 1]])"}
	neg {return "-[Unparse [lindex $a 1]]"}
	avant {return "\\avant [Unparse [lindex $a 1]]"}
	assign {return "[Unparse [lindex $a 1]] = [Unparse [lindex $a 2]]"}
	bin {
	    lassign $a - op g d
	    set gs [Unparse $g]
	    set ds [Unparse $d]
	    if {[lindex $g 0] eq "bin" && [Lbp [list sym [lindex $g 1]]] < [Lbp [list sym $op]]} {
		set gs "($gs)"
	    }
	    if {[lindex $d 0] eq "bin" && [Lbp [list sym [lindex $d 1]]] <= [Lbp [list sym $op]]} {
		set ds "($ds)"
	    }
	    return "$gs $op $ds"
	}
    }
    return ?
}

# les conjoints d'une condition (a && b && c)
proc ::attentrel::Conjoints {a} {
    if {[lindex $a 0] eq "bin" && [lindex $a 1] eq "&&"} {
	return [concat [Conjoints [lindex $a 2]] [Conjoints [lindex $a 3]]]
    }
    return [list $a]
}

# ======================================================================
# Les types des attributs
# ======================================================================

# les littéraux d'une énumération, ou {} ; mis en cache
proc ::attentrel::Enum {type} {
    variable enums
    if {[info exists enums($type)]} {return $enums($type)}
    set r {}
    if {![catch {type def $type} def]} {
	set d [string trim $def]
	if {[regexp {^"[^"]*"(\s*[,|]\s*"[^"]*")*$} $d]} {
	    set r [regexp -all -inline {"[^"]*"} $d]
	    set r [lmap x $r {string range $x 1 end-1}]
	}
    } elseif {[regexp {^\{.*\}$} $type]} {
	set r [Enum [string range $type 1 end-1]]
    }
    set enums($type) $r
}

proc ::attentrel::Numerique {type} {
    regexp {^(int|double|flag)(\(.*\))?$} $type
}

# le domaine d'un type : {S valeurs} {I bas haut} {A}
proc ::attentrel::DomaineType {type} {
    set e [Enum $type]
    if {$e ne ""} {return [list S $e]}
    if {$type eq "flag"} {return {S {0 1}}}
    if {[regexp {^int\(u,(\d+)\)$} $type -> n]} {
	return [list I 0 [expr {2 ** $n - 1}]]
    }
    if {[regexp {^int\(s,(\d+)\)$} $type -> n]} {
	return [list I [expr {-2 ** ($n - 1)}] [expr {2 ** ($n - 1) - 1}]]
    }
    if {[Numerique $type]} {return {I -Inf Inf}}
    # un type qui refuse le texte vide : tout sauf ""
    set vide {string}""
    if {[catch {type cast $type $vide}]} {return {X {""}}}
    return {A}
}

# ======================================================================
# Validation, à la définition
# ======================================================================

# spec : dict local cls avant apres texte res (classe -> actant)
proc ::attentrel::ValiderEffet {conv spec classes locaux} {
    variable attributs
    set local [dict get $spec local]
    set cls [dict get $spec cls]
    if {![info object isa class ::$cls]} {
	return -code error "convolution $conv: $local: $cls is not an entity"
    }
    foreach cote {avant apres} {
	set a [dict get $spec $cote]
	if {$a in {absent same}} continue
	ValiderArbre $conv $spec $a $cote $classes $locaux
    }
}

proc ::attentrel::Attribut {conv local cls attr} {
    variable attributs
    set types [dict get $attributs ::$cls]
    if {![dict exists $types $attr]} {
	return -code error "convolution $conv: $local: $cls has no attribute\
		\"$attr\" (has: [join [dict keys $types] {, }])"
    }
    dict get $types $attr
}

# la classe et l'actant d'un chemin
proc ::attentrel::Cible {conv spec p classes} {
    set local [dict get $spec local]
    if {[lindex $p 0] eq "apath"} {
	set a [lindex $p 1]
	if {![dict exists $classes $a]} {
	    return -code error "convolution $conv: $local: \$$a is not an\
		    entity actant"
	}
	return [list [dict get $classes $a] $a]
    }
    set c [lindex $p 1]
    if {$c eq [dict get $spec cls]} {return [list $c $local]}
    set qui [dict keys [dict filter $classes value $c]]
    if {[llength $qui] != 1} {
	return -code error "convolution $conv: $local: $c([lindex $p 2]):\
		[expr {$qui eq "" ? "no actant of class $c"
		       : "several actants of class $c ([join $qui {, }]): write \$[lindex $qui 0]([lindex $p 2])"}]"
    }
    return [list $c [lindex $qui 0]]
}

proc ::attentrel::ValiderArbre {conv spec a cote classes locaux} {
    set local [dict get $spec local]
    switch -- [lindex $a 0] {
	path - apath {
	    lassign [Cible $conv $spec $a $classes] c
	    Attribut $conv $local $c [lindex $a 2]
	}
	var {
	    if {[lindex $a 1] ni $locaux} {
		return -code error "convolution $conv: $local: \$[lindex $a 1]\
			is not an argument"
	    }
	}
	ident {
	    return -code error "convolution $conv: $local: \"[lindex $a 1]\":\
		    write a value as \"[lindex $a 1]\", an attribute as\
		    [lindex $a 1](attr)"
	}
	avant {
	    if {$cote eq "avant"} {
		return -code error "convolution $conv: $local: \\avant only\
			after \\conduit"
	    }
	    ValiderArbre $conv $spec [lindex $a 1] $cote $classes $locaux
	}
	not - neg {ValiderArbre $conv $spec [lindex $a 1] $cote $classes $locaux}
	assign {
	    if {$cote eq "avant"} {
		return -code error "convolution $conv: $local: \"=\" assigns,\
			after \\conduit only; compare with eq or =="
	    }
	    set p [lindex $a 1]
	    lassign [Cible $conv $spec $p $classes] c qui
	    if {$qui ne $local} {
		return -code error "convolution $conv: $local: [Unparse $p]\
			belongs to $qui: assign it in its own effect"
	    }
	    ValiderArbre $conv $spec $p $cote $classes $locaux
	    ValiderArbre $conv $spec [lindex $a 2] $cote $classes $locaux
	    ValiderValeurs $conv $spec $p = [lindex $a 2] $classes
	}
	bin {
	    lassign $a - op g d
	    ValiderArbre $conv $spec $g $cote $classes $locaux
	    ValiderArbre $conv $spec $d $cote $classes $locaux
	    if {$op in {eq ne == != in ni}} {
		if {[lindex $g 0] in {path apath}} {
		    ValiderValeurs $conv $spec $g $op $d $classes
		} elseif {[lindex $d 0] in {path apath}} {
		    ValiderValeurs $conv $spec $d $op $g $classes
		}
	    }
	}
    }
}

# une valeur comparée à un attribut ou affectée : dans son type
proc ::attentrel::ValiderValeurs {conv spec p op v classes} {
    set local [dict get $spec local]
    lassign [Cible $conv $spec $p $classes] c
    set t [Attribut $conv $local $c [lindex $p 2]]
    if {$op in {== !=} && ![Numerique $t]} {
	return -code error "convolution $conv: $local: [Unparse $p] is text\
		($t): compare with [expr {$op eq "==" ? "eq" : "ne"}], as in Tcl"
    }
    switch -- [lindex $v 0] {
	str - num {set vals [list [lindex $v 1]]}
	list {set vals [lindex $v 1]}
	default {return}
    }
    foreach x $vals {
	if {[catch {type cast $t $x} m]} {
	    return -code error "convolution $conv: $local: [Unparse $p]: $m"
	}
    }
}

# ======================================================================
# Exécution : l'avant vérifié, l'après appliqué et vérifié
# ======================================================================

# la valeur d'un arbre ; env : act (actant -> valeur), snap (chemin avant ->
# valeur), spec, classes
proc ::attentrel::Val {a env} {
    switch -- [lindex $a 0] {
	num - str - list {return [lindex $a 1]}
	var {return [dict get $env act [lindex $a 1]]}
	path - apath {
	    set qui [dict get $env res [Cle $a]]
	    return [[dict get $env act $qui] get [lindex $a 2]]
	}
	avant {
	    set e $env
	    dict set e avant 1
	    return [ValAvant [lindex $a 1] $e]
	}
	not {return [expr {![Val [lindex $a 1] $env]}]}
	neg {return [expr {-[Val [lindex $a 1] $env]}]}
	assign {return [Pareil [Val [lindex $a 1] $env] [Val [lindex $a 2] $env]]}
	bin {
	    lassign $a - op g d
	    switch -- $op {
		&& {return [expr {[Val $g $env] && [Val $d $env]}]}
		|| {return [expr {[Val $g $env] || [Val $d $env]}]}
	    }
	    return [::tcl::mathop::$op [Val $g $env] [Val $d $env]]
	}
    }
    error "cannot evaluate [Unparse $a]"
}

# sous \avant : les chemins lisent l'instantané pris avant le corps
proc ::attentrel::ValAvant {a env} {
    switch -- [lindex $a 0] {
	path - apath {return [dict get $env snap [Cle $a]]}
	bin {
	    lassign $a - op g d
	    return [::tcl::mathop::$op [ValAvant $g $env] [ValAvant $d $env]]
	}
	neg {return [expr {-[ValAvant [lindex $a 1] $env]}]}
    }
    return [Val $a $env]
}

proc ::attentrel::Cle {p} {
    return "[lindex $p 0] [lindex $p 1] [lindex $p 2]"
}

proc ::attentrel::Pareil {a b} {
    if {[string is double -strict $a] && [string is double -strict $b]} {
	return [expr {$a == $b}]
    }
    return [expr {$a eq $b}]
}

# avant le corps : chaque effet ; rend l'instantané (\avant, instances, et
# les fiches des actants, pour défaire)
proc ::attentrel::Avant {conv act} {
    variable effets
    variable classesConv
    set snap {}
    set rb {}
    dict for {local cls} [dict get $classesConv $conv] {
	set obj [dict get $act $local]
	if {$obj ne "" && [info object isa object $obj]
		&& [info object isa typeof $obj ::$cls]} {
	    dict set rb $obj [$obj fiche]
	}
    }
    dict set snap rb $rb
    foreach spec [dict get $effets $conv] {
	set local [dict get $spec local]
	set cls [dict get $spec cls]
	set env [dict create act $act res [dict get $spec res] snap {}]
	if {[dict get $spec avant] eq "absent"} {
	    dict set snap "inst $local" [info class instances ::$cls]
	    continue
	}
	set obj [dict get $act $local]
	Est $conv $local ::$cls $obj
	if {[dict get $spec apres] eq "same"} {
	    dict set snap "fiche $local" [$obj fiche]
	}
	foreach c [Conjoints [dict get $spec avant]] {
	    if {![Val $c $env]} {
		return -code error "$conv: $local [string trimleft $obj :]:\
			[Unparse $c] is false ([Valeurs $c $env])"
	    }
	}
	if {[dict get $spec apres] ni {absent same}} {
	    foreach p [Chemins [dict get $spec apres] 1] {
		dict set snap [Cle $p] [Val $p $env]
	    }
	}
    }
    return $snap
}

# les valeurs des chemins d'une condition, pour le message
proc ::attentrel::Valeurs {c env} {
    set r {}
    foreach p [lsort -unique [Chemins $c]] {
	lappend r "[Unparse $p] = [Val $p $env]"
    }
    join $r ", "
}

# après le corps ; les déduits disparaissent en dernier, quand tout est vérifié
proc ::attentrel::Apres {conv act snap} {
    variable effets
    set deduits {}
    foreach spec [dict get $effets $conv] {
	set local [dict get $spec local]
	set cls [dict get $spec cls]
	set av [dict get $spec avant]
	set ap [dict get $spec apres]
	set obj [dict get $act $local]
	if {$ap eq "absent"} {
	    lappend deduits $obj
	    continue
	}
	if {$av eq "absent"} {
	    if {$obj eq "" || ![info object isa object $obj]
		    || ![info object isa typeof $obj ::$cls]
		    || $obj in [dict get $snap "inst $local"]} {
		return -code error "$conv: $local must be produced, a new $cls"
	    }
	}
	if {$ap eq "same"} {
	    if {[info object isa object $obj]
		    && [$obj fiche] ne [dict get $snap "fiche $local"]} {
		return -code error "$conv: $local [string trimleft $obj :] is\
			read (\\lit), but its record changed"
	    }
	    continue
	}
	set env [dict create act $act res [dict get $spec res] snap $snap]
	# les affectations, que le corps n'a pas faites
	foreach c [Conjoints $ap] {
	    if {[lindex $c 0] ne "assign"} continue
	    set p [lindex $c 1]
	    set v [Val [lindex $c 2] $env]
	    if {![Pareil [Val $p $env] $v]} {
		$obj set [lindex $p 2] $v	;# le type et l'automate jugent
	    }
	}
	foreach c [Conjoints $ap] {
	    if {![Val $c $env]} {
		return -code error "$conv: the body must make [Unparse $c]\
			true for $local [string trimleft $obj :]\
			([Valeurs $c $env])"
	    }
	}
    }
    foreach obj $deduits {
	if {[info object isa object $obj]} {$obj destroy}
    }
}

# défaire : les fiches des actants reprennent leur valeur d'avant, les
# entités produites disparaissent
proc ::attentrel::Defaire {conv snap} {
    variable effets
    if {![dict exists $snap rb]} return
    dict for {obj f} [dict get $snap rb] {
	if {[info object isa object $obj] && [$obj fiche] ne $f} {
	    $obj restaurer $f
	}
    }
    foreach spec [dict get $effets $conv] {
	if {[dict get $spec avant] ne "absent"} continue
	set k "inst [dict get $spec local]"
	if {![dict exists $snap $k]} continue
	foreach o [info class instances ::[dict get $spec cls]] {
	    if {$o ni [dict get $snap $k]} {$o destroy}
	}
    }
}

# ======================================================================
# Composition : l'interprétation abstraite d'une chaîne de convolutions
#
# Un domaine : {S valeurs} (ensemble), {I bas haut} (intervalle), {X
# exclus} (tout sauf), {A} (quelconque). Une branche : dict classe -> {exists 0|1 attrs {a dom ...}}.
# Une condition est nécessaire (n), impossible (i) ou contingente (c).
# ======================================================================

proc ::attentrel::DomInit {cls {defauts 0}} {
    variable attributs
    set attrs {}
    dict for {a t} [dict get $attributs ::$cls] {
	dict set attrs $a [DomaineType $t]
    }
    if {$defauts} {
	# un produit : ses défauts littéraux
	variable fiches
	foreach f [Champs [dict get $fiches ::$cls]] {
	    lassign [Champ $f] t n reste
	    if {[regexp {^\s*\?=\s*(\S+)\s*$} $reste -> v] && [string index $v 0] ne "\["} {
		dict set attrs $n [expr {[Numerique $t] ? [list I $v $v] : [list S [list $v]]}]
	    }
	}
    }
    return [dict create exists 1 attrs $attrs]
}

# la valeur abstraite d'un arbre
proc ::attentrel::AVal {a br env} {
    switch -- [lindex $a 0] {
	num {return [list I [lindex $a 1] [lindex $a 1]]}
	str {return [list S [list [lindex $a 1]]]}
	list {return [list S [lindex $a 1]]}
	var {
	    set t [dict get $env types [lindex $a 1]]
	    return [expr {[info object isa class ::$t] ? {A} : [DomaineType $t]}]
	}
	path - apath {
	    set c [dict get $env cls [Cle $a]]
	    if {![dict exists $br $c attrs [lindex $a 2]]} {return {A}}
	    return [dict get $br $c attrs [lindex $a 2]]
	}
	avant {return [AVal [lindex $a 1] [dict get $env avantbr] $env]}
	neg {return [Arith - {I 0 0} [AVal [lindex $a 1] $br $env]]}
	bin {
	    lassign $a - op g d
	    if {$op in {+ - * /}} {
		return [Arith $op [AVal $g $br $env] [AVal $d $br $env]]
	    }
	}
    }
    return {A}
}

proc ::attentrel::Arith {op x y} {
    if {[lindex $x 0] ne "I" || [lindex $y 0] ne "I"} {return {A}}
    lassign $x - a b
    lassign $y - c d
    if {[catch {
	switch -- $op {
	    + {set r [list [expr {$a + $c}] [expr {$b + $d}]]}
	    - {set r [list [expr {$a - $d}] [expr {$b - $c}]]}
	    * {
		set ps [list [expr {$a * $c}] [expr {$a * $d}] [expr {$b * $c}] [expr {$b * $d}]]
		set r [list [tcl::mathfunc::min {*}$ps] [tcl::mathfunc::max {*}$ps]]
	    }
	    / {
		if {$c <= 0 && $d >= 0} {return {I -Inf Inf}}
		set ps [list [expr {$a / double($c)}] [expr {$a / double($d)}] \
			[expr {$b / double($c)}] [expr {$b / double($d)}]]
		set r [list [tcl::mathfunc::min {*}$ps] [tcl::mathfunc::max {*}$ps]]
	    }
	}
    }]} {
	return {I -Inf Inf}
    }
    return [list I {*}$r]
}

# le verdict d'une condition : n, i ou c
proc ::attentrel::AVerdict {a br env} {
    switch -- [lindex $a 0] {
	num {return [expr {[lindex $a 1] != 0 ? "n" : "i"}]}
	not {return [string map {n i i n} [AVerdict [lindex $a 1] $br $env]]}
	assign {
	    return [AVerdict [list bin == [lindex $a 1] [lindex $a 2]] $br $env]
	}
	bin {
	    lassign $a - op g d
	    switch -- $op {
		&& {
		    set x [AVerdict $g $br $env]
		    set y [AVerdict $d [ARaffiner $g $br $env] $env]
		    if {"i" in [list $x $y]} {return i}
		    if {$x eq "n" && $y eq "n"} {return n}
		    return c
		}
		|| {
		    set x [AVerdict $g $br $env]
		    set y [AVerdict $d $br $env]
		    if {"n" in [list $x $y]} {return n}
		    if {$x eq "i" && $y eq "i"} {return i}
		    return c
		}
	    }
	    return [Comparer $op [AVal $g $br $env] [AVal $d $br $env]]
	}
    }
    return c
}

proc ::attentrel::Comparer {op x y} {
    set kx [lindex $x 0]
    set ky [lindex $y 0]
    switch -- $op {
	eq - == - ne - != {
	    if {$kx eq "S" && $ky eq "S"} {
		set vx [lindex $x 1]
		set vy [lindex $y 1]
		set commun [lmap v $vx {expr {$v in $vy ? $v : [continue]}}]
		if {[llength $vx] == 1 && $vx eq $vy} {set r n} elseif {$commun eq ""} {set r i} else {set r c}
	    } elseif {$kx eq "I" && $ky eq "I"} {
		lassign $x - a b
		lassign $y - c d
		if {$a == $b && $c == $d && $a == $c} {set r n} elseif {$b < $c || $d < $a} {set r i} else {set r c}
	    } elseif {"$kx$ky" in {SX XS}} {
		# un ensemble contre « tout sauf » : impossible s'il n'a que des exclus
		set vs [lindex [expr {$kx eq "S" ? $x : $y}] 1]
		set ex [lindex [expr {$kx eq "X" ? $x : $y}] 1]
		set r [expr {[lmap v $vs {expr {$v in $ex ? [continue] : $v}}] eq "" ? "i" : "c"}]
	    } else {
		return c
	    }
	    return [expr {$op in {ne !=} ? [string map {n i i n} $r] : $r}]
	}
	in - ni {
	    if {$kx ne "S" || $ky ne "S"} {return c}
	    set vx [lindex $x 1]
	    set vy [lindex $y 1]
	    set dedans [lmap v $vx {expr {$v in $vy ? $v : [continue]}}]
	    if {[llength $dedans] == [llength $vx]} {set r n} elseif {$dedans eq ""} {set r i} else {set r c}
	    return [expr {$op eq "ni" ? [string map {n i i n} $r] : $r}]
	}
	< - <= - > - >= {
	    if {$kx ne "I" || $ky ne "I"} {return c}
	    if {$op in {> >=}} {
		set t $x; set x $y; set y $t
		set op [string map {> <} $op]
	    }
	    lassign $x - a b
	    lassign $y - c d
	    if {$op eq "<"} {
		if {$b < $c} {return n}
		if {$a >= $d} {return i}
	    } else {
		if {$b <= $c} {return n}
		if {$a > $d} {return i}
	    }
	    return c
	}
    }
    return c
}

# la branche où la condition est vraie (resserrée) ; {} : vide
proc ::attentrel::ARaffiner {a br env} {
    switch -- [lindex $a 0] {
	bin {
	    lassign $a - op g d
	    if {$op eq "&&"} {
		set b [ARaffiner $g $br $env]
		if {$b eq ""} {return {}}
		return [ARaffiner $d $b $env]
	    }
	    if {$op eq "||"} {
		# un côté impossible : l'autre doit tenir
		if {[AVerdict $g $br $env] eq "i"} {return [ARaffiner $d $br $env]}
		if {[AVerdict $d $br $env] eq "i"} {return [ARaffiner $g $br $env]}
		return $br
	    }
	    if {[lindex $g 0] in {path apath}} {
		return [Resserrer $g $op [AVal $d $br $env] $br $env]
	    }
	    if {[lindex $d 0] in {path apath}} {
		set inv [dict get {< > <= >= > < >= <= == == != != eq eq ne ne} $op]
		if {$op in {in ni}} {return $br}
		return [Resserrer $d $inv [AVal $g $br $env] $br $env]
	    }
	}
	assign {
	    return [ARaffiner [list bin == [lindex $a 1] [lindex $a 2]] $br $env]
	}
	not {
	    set c [lindex $a 1]
	    if {[lindex $c 0] eq "bin"} {
		set neg [dict get {== != != == eq ne ne eq < >= <= > > <= >= < in ni ni in && && || ||} [lindex $c 1]]
		if {$neg ni {&& ||}} {
		    return [ARaffiner [list bin $neg [lindex $c 2] [lindex $c 3]] $br $env]
		}
	    }
	}
    }
    return $br
}

proc ::attentrel::Resserrer {p op v br env} {
    set c [dict get $env cls [Cle $p]]
    set attr [lindex $p 2]
    if {![dict exists $br $c attrs $attr]} {return $br}
    set dom [dict get $br $c attrs $attr]
    set k [lindex $dom 0]
    switch -- $op {
	eq - == {
	    if {$k eq "S" && [lindex $v 0] eq "S"} {
		set n [lmap x [lindex $dom 1] {expr {$x in [lindex $v 1] ? $x : [continue]}}]
		if {$n eq ""} {return {}}
		set dom [list S $n]
	    } elseif {$k eq "I" && [lindex $v 0] eq "I"} {
		set dom [Inter $dom $v]
		if {$dom eq ""} {return {}}
	    } elseif {$k eq "A"} {
		set dom $v
	    } elseif {$k eq "X" && [lindex $v 0] eq "S"} {
		set n [lmap x [lindex $v 1] {expr {$x in [lindex $dom 1] ? [continue] : $x}}]
		if {$n eq ""} {return {}}
		set dom [list S $n]
	    }
	}
	ne - != {
	    if {$k eq "S" && [lindex $v 0] eq "S" && [llength [lindex $v 1]] == 1} {
		set n [lmap x [lindex $dom 1] {expr {$x in [lindex $v 1] ? [continue] : $x}}]
		if {$n eq ""} {return {}}
		set dom [list S $n]
	    } elseif {$k in {A X} && [lindex $v 0] eq "S" && [llength [lindex $v 1]] == 1} {
		set ex [expr {$k eq "X" ? [lindex $dom 1] : {}}]
		set dom [list X [lsort -unique [concat $ex [lindex $v 1]]]]
	    }
	}
	in {
	    if {$k eq "S" && [lindex $v 0] eq "S"} {
		set n [lmap x [lindex $dom 1] {expr {$x in [lindex $v 1] ? $x : [continue]}}]
		if {$n eq ""} {return {}}
		set dom [list S $n]
	    } elseif {$k eq "A" && [lindex $v 0] eq "S"} {
		set dom $v
	    }
	}
	ni {
	    if {$k eq "S" && [lindex $v 0] eq "S"} {
		set n [lmap x [lindex $dom 1] {expr {$x in [lindex $v 1] ? [continue] : $x}}]
		if {$n eq ""} {return {}}
		set dom [list S $n]
	    }
	}
	< - <= {
	    if {$k eq "I" && [lindex $v 0] eq "I"} {
		set dom [Inter $dom [list I -Inf [lindex $v 2]]]
		if {$dom eq ""} {return {}}
	    }
	}
	> - >= {
	    if {$k eq "I" && [lindex $v 0] eq "I"} {
		set dom [Inter $dom [list I [lindex $v 1] Inf]]
		if {$dom eq ""} {return {}}
	    }
	}
    }
    dict set br $c attrs $attr $dom
    return $br
}

proc ::attentrel::Inter {x y} {
    set a [expr {max([lindex $x 1], [lindex $y 1])}]
    set b [expr {min([lindex $x 2], [lindex $y 2])}]
    if {$a > $b} {return {}}
    return [list I $a $b]
}

proc ::attentrel::Dom {dom} {
    switch -- [lindex $dom 0] {
	S {
	    set v [lindex $dom 1]
	    if {[llength $v] == 1} {return "= [lindex $v 0]"}
	    return "∈ {[join $v {, }]}"
	}
	I {
	    lassign $dom - a b
	    if {$a == $b} {return "= [Nombre $a]"}
	    set g [expr {$a eq "-Inf" ? "\]" : "\["}]
	    set d [expr {$b eq "Inf" ? "\[" : "\]"}]
	    return "∈ $g[Nombre $a], [Nombre $b]$d"
	}
	X {
	    return "≠ [join [lmap v [lindex $dom 1] {format {"%s"} $v}] {, }]"
	}
    }
    return "quelconque"
}

proc ::attentrel::Nombre {x} {
    if {$x eq "Inf"} {return "+∞"}
    if {$x eq "-Inf"} {return "-∞"}
    if {[string is double -strict $x] && $x == int($x) && abs($x) < 1e15} {
	return [expr {int($x)}]
    }
    return $x
}

# processus CONVOLUTION... : la chaîne suivie sans rien exécuter ; une entité
# par classe. Rend un rapport : le verdict de chaque étape, les branches, et
# l'effet de la chaîne, écrit lui-même comme un effet.
#
#   nécessaire   la condition est vraie dans tout ce que la chaîne permet
#   requis       elle ne porte que sur l'état de départ : elle devient la
#                précondition de la chaîne
#   contingent   elle dépend de ce que la chaîne a produit ou changé, ou d'un
#                argument : vraie dans certaines exécutions seulement
#   impossible   fausse dans tout ce que la chaîne permet
#
# Chaque entité est enfin rangée selon son existence aux deux bouts de la
# chaîne : traversante, fait, consommée, flux (Sorte).
#
# Une branche : dict label, etat (classe -> {exists attrs}), debut (classe
# -> son état de départ, ou absent), requis (classe -> conditions), libres
# (les « classe attr » que la chaîne a produits ou changés).
proc ::attentrel::processus {args} {
    variable effets
    variable champs
    set branches [list [dict create label {} etat {} debut {} requis {} libres {}]]
    set lignes {}
    foreach conv $args {
	if {![dict exists $effets $conv]} {
	    return -code error "processus: $conv is not a convolution"
	}
	set types [dict get $champs $conv]
	foreach spec [dict get $effets $conv] {
	    set local [dict get $spec local]
	    set cls [dict get $spec cls]
	    set av [dict get $spec avant]
	    set ap [dict get $spec apres]
	    set env [dict create types $types cls {}]
	    set vues {}
	    foreach a [list $av $ap] {
		if {$a in {absent same}} continue
		foreach p [Chemins $a] {
		    set c [Classe $conv [dict get $spec res [Cle $p]]]
		    dict set env cls [Cle $p] $c
		    if {$c ne $cls} {lappend vues $c}
		}
	    }
	    set kinds {}		;# n r c, par branche vivante
	    set requis {}
	    set contingents {}
	    set mortes {}		;# label -> raison
	    set nouvelles {}
	    foreach b $branches {
		set etat [dict get $b etat]
		# les autres classes nommées : leur état de départ, si nouveau
		foreach c [lsort -unique $vues] {
		    if {![dict exists $etat $c]} {
			dict set etat $c [DomInit $c]
			dict set b debut $c [DomInit $c]
		    }
		}
		set kind n
		if {$av eq "absent"} {
		    if {[dict exists $etat $cls] && [dict get $etat $cls exists]} {
			dict set mortes [dict get $b label] "$cls existe déjà"
			continue
		    }
		    dict set etat $cls [DomInit $cls 1]
		    dict set b debut $cls absent
		    foreach a [dict keys [dict get $etat $cls attrs]] {
			dict lappend b libres "$cls $a"
		    }
		} else {
		    if {![dict exists $etat $cls]} {
			dict set etat $cls [DomInit $cls]
			dict set b debut $cls [DomInit $cls]
		    }
		    if {![dict get $etat $cls exists]} {
			dict set mortes [dict get $b label] "$cls n'existe plus"
			continue
		    }
		    set mort ""
		    foreach c [Conjoints $av] {
			switch -- [AVerdict $c $etat $env] {
			    i {
				set mort [Unparse $c]
				set d [Domaines $c $etat $env]
				if {$d ne ""} {append mort ", mais $d"}
				break
			    }
			    c {
				if {[Libre $c $b $env]} {
				    lappend requis [Unparse $c]
				    if {$kind eq "n"} {set kind r}
				    set pr [Proprio $c $env $cls]
				    set rq [dict get $b requis]
				    dict lappend rq $pr [Unparse $c]
				    dict set b requis $rq
				    set etat [ARaffiner $c $etat $env]
				    # l'état de départ est resserré de même
				    foreach p [Chemins $c] {
					set pc [dict get $env cls [Cle $p]]
					set pa [lindex $p 2]
					dict set b debut $pc attrs $pa \
						[dict get $etat $pc attrs $pa]
				    }
				    continue
				}
				set dom [Domaines $c $etat $env]
				if {[dict get $b label] ne ""} {
				    set dom "dans la branche [join [dict get $b label] {, }] : $dom"
				}
				lappend contingents [Unparse $c] $dom
				set kind c
			    }
			}
			set etat [ARaffiner $c $etat $env]
			if {$etat eq ""} {set mort [Unparse $c]; break}
		    }
		    if {$mort ne ""} {
			dict set mortes [dict get $b label] $mort
			continue
		    }
		}
		lappend kinds $kind
		# l'après
		dict set env avantbr $etat
		if {$ap eq "absent"} {
		    dict set etat $cls exists 0
		    dict set b etat $etat
		    lappend nouvelles $b
		    continue
		}
		if {$ap eq "same"} {
		    dict set b etat $etat
		    lappend nouvelles $b
		    continue
		}
		set touches {}
		foreach c [Conjoints $ap] {
		    if {[lindex $c 0] eq "assign"} {
			set a [lindex $c 1 2]
			dict set etat $cls attrs $a [AVal [lindex $c 2] [dict get $env avantbr] $env]
			lappend touches $a
			continue
		    }
		    # une condition sur ses propres attributs : ils ont pu
		    # changer, on repart de leur type
		    foreach p [Chemins $c] {
			if {[dict get $env cls [Cle $p]] eq $cls} {
			    set a [lindex $p 2]
			    dict set etat $cls attrs $a [DomaineType [Typeof $cls $a]]
			    lappend touches $a
			}
		    }
		    set e2 [ARaffiner $c $etat $env]
		    if {$e2 ne ""} {set etat $e2}
		}
		foreach a [lsort -unique $touches] {
		    if {"$cls $a" ni [dict get $b libres]} {
			dict lappend b libres "$cls $a"
		    }
		}
		# une alternative sur une énumération : une branche par valeur
		set split 0
		foreach a [lsort -unique $touches] {
		    set dom [dict get $etat $cls attrs $a]
		    if {[lindex $dom 0] eq "S" && [llength [lindex $dom 1]] > 1} {
			foreach x [lindex $dom 1] {
			    set nb $b
			    set e3 $etat
			    dict set e3 $cls attrs $a [list S [list $x]]
			    dict set nb etat $e3
			    dict lappend nb label "$cls\($a) = \"$x\""
			    lappend nouvelles $nb
			}
			set split 1
			break
		    }
		}
		if {!$split} {
		    dict set b etat $etat
		    lappend nouvelles $b
		}
	    }
	    # le verdict de l'étape
	    set nom "[format %-20s $conv] [format %-10s $local]"
	    set marge [string repeat " " 32]
	    if {$kinds eq ""} {
		lappend lignes "$nom impossible : [lindex $mortes 1]"
		lappend lignes "→ la chaîne s'arrête à $conv"
		return [join $lignes \n]
	    }
	    set dit {}
	    if {"c" in $kinds} {
		set vus {}
		foreach {t d} $contingents {
		    if {$t in $vus} continue
		    lappend vus $t
		    lappend dit "contingent : $t   ($d)"
		}
	    }
	    foreach t [lsort -unique $requis] {
		lappend dit "requis : $t"
	    }
	    if {$dit eq ""} {set dit nécessaire}
	    set l "$nom [join $dit "\n$marge"]"
	    dict for {lab raison} $mortes {
		append l "\n$marge" "impossible dans la branche\
			[join $lab {, }] : $raison"
	    }
	    if {[llength $nouvelles] > [llength $branches] - [dict size $mortes]} {
		set ls [lmap b $nouvelles {lindex [dict get $b label] end}]
		append l "\n$marge" "branches : [join $ls { | }]"
	    }
	    lappend lignes $l
	    set branches $nouvelles
	}
    }
    # l'effet de la chaîne, par branche
    lappend lignes "effet :"
    foreach b $branches {
	set lab [dict get $b label]
	set pre "  "
	if {$lab ne ""} {
	    lappend lignes "  [join $lab {, }] :"
	    set pre "    "
	}
	dict for {cls deb} [dict get $b debut] {
	    set fin [dict get $b etat $cls]
	    if {$deb eq "absent"} {
		set gauche ()
	    } elseif {[dict exists $b requis $cls]} {
		set gauche [join [dict get $b requis $cls] " && "]
	    } else {
		set gauche $cls
	    }
	    if {![dict get $fin exists]} {
		set droite ()
	    } else {
		set ds {}
		dict for {a d} [dict get $fin attrs] {
		    if {"$cls $a" in [dict get $b libres]} {
			set x [Decrire $cls $a $d]
			if {$x ne ""} {lappend ds $x}
		    }
		}
		set droite [expr {$ds eq "" ? $cls : [join $ds " && "]}]
	    }
	    set l "$pre$cls : $gauche \\conduit $droite"
	    append l "   ([Sorte $cls $deb $fin])"
	    lappend lignes $l
	}
    }
    join $lignes \n
}

# ce qu'est une entité pour la chaîne, d'après son existence aux deux bouts :
# traversante (X \conduit X), fait (() \conduit X), consommée (X \conduit ()),
# flux (() \conduit () : né et clos dans la chaîne). Un fait que d'autres
# convolutions savent déduire est un flux resté ouvert.
proc ::attentrel::Sorte {cls deb fin} {
    variable effets
    set existe [dict get $fin exists]
    if {$deb ne "absent"} {
	return [expr {$existe ? "traversante" : "consommée"}]
    }
    if {!$existe} {return flux}
    set qui {}
    dict for {conv specs} $effets {
	foreach spec $specs {
	    if {[dict get $spec cls] eq $cls && [dict get $spec apres] eq "absent"} {
		lappend qui $conv
	    }
	}
    }
    if {$qui eq ""} {return fait}
    return "flux ouvert : [join [lsort -unique $qui] { ou }] le clôt"
}

# une condition qui ne porte que sur l'état de départ (rien de produit, de
# changé, ni d'argument)
proc ::attentrel::Libre {c b env} {
    if {[regexp {\{?var } $c]} {return 0}
    foreach p [Chemins $c] {
	set pc [dict get $env cls [Cle $p]]
	if {[dict exists $b debut $pc] && [dict get $b debut $pc] eq "absent"} {
	    return 0
	}
	if {"$pc [lindex $p 2]" in [dict get $b libres]} {return 0}
    }
    return 1
}

# la classe dont une condition parle (la première nommée)
proc ::attentrel::Proprio {c env cls} {
    set p [lindex [Chemins $c] 0]
    if {$p eq ""} {return $cls}
    dict get $env cls [Cle $p]
}

# un domaine, écrit dans la langue des effets
proc ::attentrel::Decrire {cls a d} {
    set p "$cls\($a)"
    switch -- [lindex $d 0] {
	S {
	    set v [lindex $d 1]
	    if {[llength $v] == 1} {return "$p = \"$v\""}
	    return "$p in {[join [lmap x $v {format {"%s"} $x}] { }]}"
	}
	I {
	    lassign $d - lo hi
	    if {$lo == $hi} {return "$p = [Nombre $lo]"}
	    set r {}
	    if {$lo ne "-Inf"} {lappend r "$p >= [Nombre $lo]"}
	    if {$hi ne "Inf"} {lappend r "$p <= [Nombre $hi]"}
	    return [join $r " && "]
	}
	X {
	    return [join [lmap v [lindex $d 1] {format {%s ne "%s"} $p $v}] " && "]
	}
    }
    return ""
}

proc ::attentrel::Typeof {cls a} {
    variable attributs
    dict get $attributs ::$cls $a
}

proc ::attentrel::Classe {conv local} {
    variable classesConv
    dict get $classesConv $conv $local
}

proc ::attentrel::Domaines {c br env} {
    set r {}
    foreach p [lsort -unique [Chemins $c]] {
	set k [Cle $p]
	if {[dict exists $env cls $k]} {
	    set cl [dict get $env cls $k]
	    if {[dict exists $br $cl attrs [lindex $p 2]]} {
		lappend r "[Unparse $p] [Dom [dict get $br $cl attrs [lindex $p 2]]]"
	    }
	}
    }
    join $r ", "
}
