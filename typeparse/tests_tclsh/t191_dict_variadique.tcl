# 17 décembre (étape 4) : {dict.T}args, des paires clé valeur ; keys.(…) et values.(…) disent les marques des clés et des valeurs.
proc t {nom script} { if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }; puts [format "%-10s %s" $nom $r] }
t dict      {proc p1 {{dict.int}args} { list [dict keys $args] [type get $args] }; p1 a 1 b 2}
t vide      {p1}
t impair    {p1 a 1 b}
t typeval   {p1 a x}
t avant     {proc p2 {{string}x; {dict}args} { list $x [dict get $args k] }; p2 X k v}
t info      {info args p2}
proc sw {{string}x; {{dict.string}(keys.(~,glob,eq,==), values.(<<))}args} {
    set r {}
    dict for {k v} $args { lappend r [list $k [mark get k] $v] }
    set r
}
t marques    {sw X {~}^a corps1 {eq}b corps2}
t clerefus   {sw X {<<}a corps}
t valrefus   {sw X {~}a {~}corps}
t valok      {sw X a {<<}corps}
t info2      {info args sw}
