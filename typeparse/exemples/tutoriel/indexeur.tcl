# Le parseur et le compilateur de « A better way to do indexation » (FM,
# https://wiki.tcl-lang.org/page/A+better+way+to+do+indexation), récrits
# avec des types et des chemins.
#
# Même architecture que la page (sur le modèle de tclCompExpr.c) :
#   - un tableau de noeuds, un noeud par opérateur ; les opérandes à part ;
#   - left/right : > 0 un noeud, < 0 un opérande, 0 rien ;
#   - l'arbre se construit sans pile : « incomplete » et le lien p.prev ;
#   - la compilation parcourt l'arbre sur place avec des marques
#     (MARK_LEFT, MARK_RIGHT, MARK_PARENT), sans récursion ;
#   - le résultat est un script Tcl (dict get, lindex, lrange, lmap) que
#     « get » évalue chez l'appelant.
# Ce qui change : le tableau de noeuds est une variable typée list.noeud ;
# chaque lecture ou écriture d'un champ est un chemin, là où la page
# enchaînait dict get / dict set / lset.

namespace eval idx {
    # lexèmes et précédences (plus fort = lie plus fort)
    variable prec [dict create END 1 START 2 CLOSE_PAREN 3 OPEN_PAREN 4 \
	    COMMA 5 DOT 6 RANGE 7]
    variable MARK_LEFT 1 MARK_RIGHT 2 MARK_PARENT 3

    type def lien    {{int}parent; {int}prev}
    type def code    {{string}imbrique; {string}cright; {string}text;
		      {list}items}
    type def noeud   {{string}lexeme; {int}precedence; {int}mark; {lien}p;
		      {int}left; {int}right; {code}result; {int}multiple}
    type def operande {{string}kind; {string}text}
}

# Un noeud neuf, en fin de tableau ; rend son numéro.
proc idx::Nouveau {lexeme} {
    upvar 1 N N
    variable prec
    set N(end+1) [list $lexeme [dict get $prec $lexeme] 1 {0 0} 0 0 {{} {} {} {}} 0]
    expr {[llength $N] - 1}
}

# ---------------------------------------------------------------- lexique
# Un lexème à partir de la position i : rend {lexeme littéral longueur}.
proc idx::Lexeme {src i} {
    set c [string index $src $i]
    switch -- $c {
	""  { return {END {} 0} }
	,   { return {COMMA {} 1} }
	.   { return {DOT {} 1} }
	:   { return {RANGE {} 1} }
	(   { return {OPEN_PAREN {} 1} }
	)   { return {CLOSE_PAREN {} 1} }
	' - \" {
	    set j [string first $c $src [expr {$i + 1}]]
	    if {$j < 0} { error "unclosed $c in \"$src\"" }
	    set t [string range $src [expr {$i + 1}] [expr {$j - 1}]]
	    return [list [expr {$c eq "'" ? "KEY" : "TAG"}] $t [expr {$j - $i + 1}]]
	}
	$ {
	    regexp -start [expr {$i + 1}] {\A[\w:]+} $src v
	    return [list VARIABLE $v [expr {[string length $v] + 1}]]
	}
    }
    if {![regexp -start $i {\A(?:end(?:[-+]\d+)?|-?\d+|[\w-]+)} $src w]} {
	error "bad character \"$c\" in \"$src\""
    }
    set kind [expr {[regexp {^(end([-+]\d+)?|-?\d+)$} $w] ? "INDEX" : "BAREWORD"}]
    list $kind $w [string length $w]
}

# ---------------------------------------------------------------- parseur
# Remplit N (list.noeud) et O (list.operande) chez l'appelant.
proc idx::Parse {src} {
    upvar 1 N N O O
    variable prec
    set {list.noeud}N
    set {list.operande}O
    Nouveau START
    set incomplete 0
    set last 0			;# le dernier complet : < 0 un opérande, > 0 un noeud
    set attend 1		;# 1 : on attend un opérande
    set i 0
    while 1 {
	while {[string is space -strict [string index $src $i]]} { incr i }
	lassign [Lexeme $src $i] lex lit len
	incr i $len
	switch -- $lex {
	    INDEX - BAREWORD - KEY - TAG - VARIABLE {
		if {!$attend} { error "missing operator before \"$lit\"" }
		set O(end+1) [list $lex $lit]
		set last [expr {-[llength $O]}]
		set attend 0
		continue
	    }
	    OPEN_PAREN {
		if {!$attend} { error "missing operator before \"(\"" }
		set n [Nouveau OPEN_PAREN]
		set N($n.mark) 2				;# MARK_RIGHT
		set N($n.p.prev) $incomplete
		set incomplete $n
		set last $n
		set attend 1
		continue
	    }
	}
	# un opérateur binaire (ou CLOSE_PAREN, END) : réduire
	if {$attend} { error "missing operand before [string tolower $lex]" }
	set complete $last
	set p [dict get $prec $lex]
	while {$N($incomplete.precedence) >= $p} {
	    set N($incomplete.right) $complete
	    if {$complete > 0} { set N($complete.p.parent) $incomplete }
	    switch -- $N($incomplete.lexeme) {
		START {
		    if {$lex ne "END"} { error "unbalanced \")\" in \"$src\"" }
		    return
		}
		OPEN_PAREN {
		    if {$lex ne "CLOSE_PAREN"} { error "missing \")\" in \"$src\"" }
		    set complete $incomplete
		    set incomplete $N($incomplete.p.prev)
		    break
		}
	    }
	    set complete $incomplete
	    set incomplete $N($incomplete.p.prev)
	}
	if {$lex eq "CLOSE_PAREN"} {
	    if {$N($complete.lexeme) ne "OPEN_PAREN"} { error "unbalanced \")\" in \"$src\"" }
	    set last $complete
	    continue			;# attend reste 0 : (…) est un opérande
	}
	if {$lex eq "END"} { error "unbalanced \"(\" in \"$src\"" }
	set n [Nouveau $lex]
	set N($n.left) $complete
	if {$complete > 0} { set N($complete.p.parent) $n }
	set N($n.p.prev) $incomplete
	set incomplete $n
	set last $n
	set attend 1
    }
}

# --------------------------------------------------------------- compilateur
# Le code d'un opérande dans le conteneur c.
proc idx::Feuille {o c} {
    upvar 1 O O
    set t $O($o.text)
    switch -- $O($o.kind) {
	INDEX    { return "\[lindex $c [list $t]\]" }
	KEY - BAREWORD { return "\[dict get $c [list $t]\]" }
	TAG      { return "\[string cat [list $t]\]" }
	VARIABLE { return "\[::idx::Pas $c \$[list $t]\]" }
    }
}
# $x dans un chemin : un entier ou end est un index, sinon une clé (la page)
proc idx::Pas {c k} {
    if {[regexp {^(end([-+]\d+)?|-?\d+)$} $k]} { lindex $c $k } else { dict get $c $k }
}

# Le code d'un fils (opérande ou noeud) dans le conteneur c.
proc idx::Fils {f c} {
    upvar 1 N N O O
    if {$f < 0} { return [Feuille [expr {-$f - 1}] $c] }
    return $N($f.result.text)
}
proc idx::Multiple {f} {
    upvar 1 N N
    expr {$f > 0 && $N($f.multiple)}
}
# Les éléments d'une collecte : une virgule non parenthésée se déplie.
proc idx::Elements {f c} {
    upvar 1 N N O O
    if {$f > 0 && $N($f.lexeme) eq "COMMA"} { return $N($f.result.items) }
    list [Fils $f $c]
}

proc idx::Compile {var} {
    upvar 1 N N O O
    set N(0.result.imbrique) "\[set [list $var]\]"
    set n 0
    while 1 {
	set c $N($n.result.imbrique)
	switch -- $N($n.mark) {
	    1 {						;# MARK_LEFT
		set N($n.mark) 2
		set l $N($n.left)
		if {$l > 0} {
		    set N($l.result.imbrique) $c	;# même conteneur
		    set n $l
		    continue
		}
	    }
	    2 {						;# MARK_RIGHT
		set N($n.mark) 3
		set l $N($n.left)
		set cr $c
		if {$N($n.lexeme) eq "DOT"} {		;# à droite : dans le résultat de gauche
		    set cr [expr {[Multiple $l] ? "\$e$n" : [Fils $l $c]}]
		}
		set N($n.result.cright) $cr
		set r $N($n.right)
		if {$r > 0} {
		    set N($r.result.imbrique) $cr
		    set n $r
		    continue
		}
	    }
	    3 {						;# MARK_PARENT : émettre
		Fermer $n
		set l $N($n.left)
		set r $N($n.right)
		set cr $N($n.result.cright)
		switch -- $N($n.lexeme) {
		    START {
			set code [Fils $r $cr]
			return [string range $code 1 end-1]
		    }
		    OPEN_PAREN {
			set N($n.result.text) [Fils $r $cr]
			set N($n.multiple) [Multiple $r]
		    }
		    RANGE {
			if {$l > 0 || $r > 0} { error "the bounds of a range are indices" }
			set a $O([expr {-$l - 1}].text)
			set b $O([expr {-$r - 1}].text)
			set N($n.result.text) "\[lrange $c [list $a] [list $b]\]"
			set N($n.multiple) 1
		    }
		    COMMA {
			# items : les éléments ; « list » est ajouté quand un
			# autre opérateur reçoit la collecte (Fermer)
			set N($n.result.items) [concat [Elements $l $c] [Elements $r $c]]
			set N($n.multiple) 1
		    }
		    DOT {
			set R [Fils $r $cr]
			if {[Multiple $l]} {
			    set N($n.result.text) "\[lmap e$n [Fils $l $c] [list [string range $R 1 end-1]]\]"
			    set N($n.multiple) 1
			} else {
			    set N($n.result.text) $R
			    set N($n.multiple) [Multiple $r]
			}
		    }
		}
		set n $N($n.p.parent)
		continue
	    }
	}
    }
}
# Une collecte devient une commande « list » dès qu'un autre opérateur
# qu'une virgule la reçoit.
proc idx::Fermer {n} {
    upvar 1 N N
    foreach f [list $N($n.left) $N($n.right)] {
	if {$f > 0 && $N($f.lexeme) eq "COMMA" && $N($n.lexeme) ne "COMMA"} {
	    set N($f.result.text) "\[list [join $N($f.result.items)]\]"
	    set N($f.lexeme) GROUP
	}
    }
}

# Le script d'un chemin, compilé une fois (cache).
proc idx::script {ref} {
    variable cache
    if {![info exists cache($ref)]} {
	set i [string first ( $ref]
	set var [string range $ref 0 $i-1]
	set path [string range $ref $i+1 end-1]
	Parse $path
	set cache($ref) [Compile $var]
    }
    return $cache($ref)
}
# get L(r0.c0) : évalué chez l'appelant.
proc idx::get {ref} {
    uplevel 1 [script $ref]
}
