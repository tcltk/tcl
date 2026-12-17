# Un graphe dont l'arène est un objet TclOO : les nœuds sont des variables
# typées de l'espace de l'objet, reliées par des liens var ; `destroy`
# libère tout ; `sweep` supprime les nœuds que les racines n'atteignent plus
# (cycles compris).
catch {type forget gnode}
type def gnode { {list}data; {list.var.gnode}edges }

oo::class create Graph {
    variable id roots

    constructor {} { set id 0; set roots {} }

    # node DATA : un nœud neuf ; rend le lien vers lui
    method node {data} {
        set n [self namespace]::n[incr id]
        set {::gnode}$n [list $data {}]
        return {&}$n
    }
    # edge A B : un arc de A vers B (deux liens)
    method edge {a b} {
        upvar 0 $a A
        lappend A(edges) $b
    }
    # unedge A B : retire l'arc
    method unedge {a b} {
        upvar 0 $a A
        set A(edges) [lsearch -all -inline -not -exact $A(edges) $b]
    }
    # data N, neighbours N : lire
    method data {n} { set ${n}(data) }
    method neighbours {n} {
        upvar 0 $n N
        lmap e $N(edges) { set ${e}(data) }
    }
    # root N : N est une racine ; sweep : balayer depuis les racines
    method root {n} { lappend roots $n }
    method sweep {} { type sweep [self namespace] $roots }
    method size {} { llength [info vars [self namespace]::n*] }
}
