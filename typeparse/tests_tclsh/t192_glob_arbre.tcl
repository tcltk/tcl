# t192 — étape 5 : % est la signification « motif glob », partout ; exec
# développe {%}motif en noms de fichiers (aucun : erreur) ; {%%}NOM est la
# variable de cmd.exe ; l'arbre des marques : la déclaration <<.(~,eq,%) dit
# les paramètres admis, l'appel les écrit {<<(%)}.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-40s %s" $label [string map [list \n |] $r]]
}
set dir [file join [pwd] t192_[pid]]
file mkdir $dir
foreach n {a.c b.c c.h} { close [open [file join $dir $n] w] }
set cwd [pwd]
set argsf [file join $cwd t192_args_[pid].tcl]
set f [open $argsf w]; puts $f {puts $argv}; close $f
set sh [info nameofexecutable]
cd $dir

puts "-- % : le motif glob"
t {mark meaning %}                       {dict get [mark meaning %] doc}
t {lsearch {%}}                          {lsearch {abc bcd cde} {%}b*}
t {lsearch -all {%}}                     {lsearch -all {abc bcd cbe} {%}*b*}
t {switch {%}}                           {switch abc {%}a* {list motif} default {list autre}}
proc m {{(%,~)}p} { mark match p abc }
t {mark match {%}}                       {m {%}a*}
t {mark match {%} refus}                 {m {%}z*}
t {rection : % non admis}                {proc n {{(~)}p} {}; n {%}x}

puts "-- exec {%}motif : les noms de fichiers"
t {développé et trié par lsort}          {lsort [exec $sh $argsf {%}*.c]}
t {mêlé aux autres mots}                 {exec $sh $argsf deb {%}*.h fin}
t {aucun fichier : erreur}               {exec $sh $argsf {%}*.zz}
# (Windows nomme la variable dans le message : {%%}PATH: …, Unix non)
t {{%%} hors d'un .bat}                  {catch {exec [info nameofexecutable] {%%}PATH} r; return -code error [regsub {^\{%%\}PATH:} $r "{%%}:"]}

puts "-- l'arbre des marques"
proc P {{{string}(<<.(~,eq,%), <)}f} { list [mark get f] $f }
t {{<<(%)} admis}                        {P {<<(%)}file*}
t {{<<(~)} admis}                        {P {<<(~)}^a}
t {{<<} nu}                              {P {<<}abc}
t {{<<(glob)} refusé}                    {P {<<(glob)}x}
t {{<} sans sous-arbre : libre}          {P {<(enc=utf-8)}x}
t {l'ancienne forme}                     {P {{<<}%}file*}
oo::class create C192 { method m {{(<<.(~,%))}f} { mark get f } }
C192 create o192
t {méthode : admis}                      {o192 m {<<(%)}x}
t {lambda : admis}                       {apply {{{(<<.(%))}f} {mark get f}} {<<(%)}y}

cd $cwd
file delete -force $dir $argsf
