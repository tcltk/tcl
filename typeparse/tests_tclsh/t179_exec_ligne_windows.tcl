# t179 — exec en lecture stricte et la ligne de commande Windows (TIP 1 § 4.4).
# Sous Windows un programme reçoit une seule ligne ; exec la reconstruit :
# les mots sont des données, échappés pour le programme (un .bat passe par
# cmd.exe /d /e:ON /v:OFF : % et ! ne sont plus développés), {"}mot est
# entouré de guillemets tel quel (find), {%%}NOM donne %NOM% développé par
# cmd (fichier batch seulement), {-raw}texte est inséré tel quel.
# Chaque ligne dit « ok » si le comportement est celui attendu sur cette
# plateforme : la sortie est la même sous Unix et sous Windows.
set win [expr {$tcl_platform(platform) eq "windows"}]
proc t {label attendu script} {
    set code [catch {uplevel 1 $script} r]
    if {$attendu eq "erreur"} {
	set ok [expr {$code == 1}]
    } else {
	set ok [expr {$code == 0 && $r eq $attendu}]
    }
    if {$ok} {
	puts [format "%-44s ok" $label]
    } else {
	puts [format "%-44s ÉCHEC : %s" $label [string map [list \n |] $r]]
    }
}
close [file tempfile tmp]
set dir [file join [file dirname $tmp] t179_[pid]]
file delete $tmp
file mkdir $dir
set sh [info nameofexecutable]
set args [file join $dir args.tcl]
set f [open $args w]; puts $f {puts -nonewline [list {*}$argv]}; close $f

puts "-- partout"
t {{"} : un guillemet dedans}            erreur {exec $sh $args {"}a"b}
t {{"} : finit par un antislash}         erreur {exec $sh $args {"}a\\}
t {{"} sans programme avant}             erreur {exec {"}x}
t {un mot sans tête reste une donnée}    {a b {a b} > %X% a!b} {exec {|}$sh $args a b "a b" > %X% a!b}
t {{"} : le programme reçoit le mot}     {{a b} Test} {exec $sh $args {"}"a b" {"}Test}

puts "-- Unix : pas de ligne de commande"
if {!$win} {
    t {{%%} refusé}                         erreur {exec $sh $args {%%}PATH}
    t {{-raw} refusé}                      erreur {exec $sh $args {-raw}x}
} else {
    puts [format "%-44s ok" {{%%} refusé}]
    puts [format "%-44s ok" {{-raw} refusé}]
}

puts "-- Windows : la ligne reconstruite"
if {$win} {
    # un .bat qui relaie ses neuf premiers arguments à tclsh (comme le test de Rust)
    set bat [file join $dir relais.bat]
    set f [open $bat w]
    puts $f "@\"[file nativename $sh]\" \"[file nativename $args]\" \"%~1\" \"%~2\" \"%~3\" \"%~4\" \"%~5\" \"%~6\" \"%~7\" \"%~8\" \"%~9\""
    close $f
    proc relais {args} {
	set r [exec {|}$::bat {*}$args]   ;# {|} : la lecture stricte
	lrange $r 0 [llength $args]-1
    }
    # sans guillemet : l'aller-retour est exact (% & ! ^ < > | et l'antislash final)
    # neuf arguments : le relais n'en transmet que neuf (%~1 à %~9)
    set durs [list %PATH% 50% {&echo pris} {dir\\} {a b} a!b {%%} {^x} {a|b<x>}]
    t {.bat : % & ! ^ | < > arrivent intacts} $durs {relais {*}$durs}
    # avec un guillemet : cmd.exe n'a pas de règle pour le décoder (ni un .bat), et
    # les bibliothèques C diffèrent (msvcrt.dll, UCRT) ; ce qui compte : rien n'est
    # exécuté, une seule ligne revient (pas de « pris » d'un echo injecté)
    t {.bat : un guillemet n'injecte rien}    1 {llength [split [string trim [exec {|}$bat {"&echo pris} a"b]] \n]}
    t {.bat : {%%}COMSPEC développé}          [list $env(COMSPEC)] {set r [exec $bat {%%}COMSPEC]; lrange $r 0 0}
    t {.bat : un saut de ligne refusé}       erreur {exec {|}$bat "a\nb"}
    t {.exe : {%%} refusé}                    erreur {exec $sh $args {%%}PATH}
    t {.exe : {-raw} inséré tel quel}        {{a bc}} {exec $sh $args {-raw}{"a b"c}}
    # un .exe : la règle de la bibliothèque C, guillemets compris (\" pour les deux)
    set dursx [concat $durs [list {a"b} {"&echo pris} {a\\"b} {fin\\}]]
    t {.exe : les données reviennent}        $dursx {exec {|}$sh $args {*}$dursx}
    set ft [file join $dir f.txt]
    set f [open $ft w]; puts $f "aa\nzz Test\nbb"; close $f
    t {find : {"}Test trouve la ligne}       1 {regexp {: 1$} [exec find /c {"}Test [file nativename $ft]]}
    t {find : sans {"}, la syntaxe de find}  erreur {exec find /c Test [file nativename $ft] {|}$sh $args}
} else {
    foreach l {{.bat : % & ! ^ | < > arrivent intacts} {.bat : un guillemet n'injecte rien} {.bat : {%%}COMSPEC développé}
	    {.bat : un saut de ligne refusé} {.exe : {%%} refusé}
	    {.exe : {-raw} inséré tel quel} {.exe : les données reviennent}
	    {find : {"}Test trouve la ligne} {find : sans {"}, la syntaxe de find}} {
	puts [format "%-44s ok" $l]
    }
}
catch {file delete -force $dir}
