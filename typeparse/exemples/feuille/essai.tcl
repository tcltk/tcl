source [file join [file dirname [info script]] poutre.tcl]
Sheet create s
poutre s
puts "-- la section retenue et les vérifications"
puts [s show h tf tw b masse classe taux_M taux_V taux_MV taux_w]
puts "-- portée 7,5 m → 9 m : la chaîne se recalcule"
puts "changées : [s set L 9000]"
puts [s show h b masse taux_M taux_w]
s input portee_bis 6000 mm "une donnée saisie, que rien ne lit"
puts "-- cases que rien ne lit (hors résultats) : [s unused]"
puts "-- un cycle est refusé"
puts [catch {s formula h {$b / 2} mm} e]:$e
puts "h n'a pas changé : [s get h]"
puts "-- une case inconnue"
puts [catch {s formula x {$zz + 1} ""} e]:$e
puts "-- ne garder que ce qui contribue aux résultats : [s prune] case(s) retirée(s)"
puts "-- le graphe (Graphviz) : [llength [split [s dot] \n]] lignes"
s destroy
