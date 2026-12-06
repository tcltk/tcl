/*
 * tclAnnot.h --
 *
 *	L'API C des annotations (TIP « Annotations ») : une annotation est une
 *	option portée par un objet, sans place dans objv (arité constante). Sa
 *	valeur est une forêt : un ensemble de chemins (a.b.c), chaque feuille
 *	avec ou sans valeur, écrit comme les notes (`,` sépare des sœurs, `.`
 *	descend, `(…)` groupe, `=` donne une valeur, `"…"` cite).
 *
 *	Nature : TCL_ANNOT_OPTION, une option de mot (écrite {…}mot ou posée
 *	par annotate), qui expire avec la commande qui reçoit le mot ;
 *	TCL_ANNOT_NOTE, des notes, données qui suivent la valeur.
 *
 *	Les chemins sont des listes de clés (keyc, keyv), comme
 *	Tcl_DictObjGetKeyList. Les écritures se font SUR PLACE, sur un objet
 *	non partagé (comme Tcl_ListObjAppendElement) : la chaîne ne change pas.
 *
 *	Prototype : ces fonctions sont exportées par la bibliothèque, pas encore
 *	par la table des stubs.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#ifndef TCLANNOT_H
#define TCLANNOT_H

#include "tcl.h"

#define TCL_ANNOT_NONE		0
#define TCL_ANNOT_OPTION	1
#define TCL_ANNOT_NOTE		2

/* Test et lecture */
int		Tcl_IsAnnotated(Tcl_Obj *objPtr);
int		Tcl_GetAnnotationKind(Tcl_Obj *objPtr);
Tcl_Obj *	Tcl_GetAnnotatedValue(Tcl_Obj *objPtr);
Tcl_Obj *	Tcl_GetAnnotation(Tcl_Obj *objPtr);
int		Tcl_AnnotationHas(Tcl_Obj *objPtr, Tcl_Size keyc,
		    Tcl_Obj *const keyv[]);
int		Tcl_AnnotationGet(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Size keyc, Tcl_Obj *const keyv[], Tcl_Obj **resultPtr);
int		Tcl_AnnotationGetLeaves(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Obj **leavesPtr);
int		Tcl_GetAnnotationFromObj(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    const char *const *tablePtr, const char *msg, int flags,
		    int *indexPtr);

/* Écriture */
Tcl_Obj *	Tcl_NewAnnotatedObj(Tcl_Interp *interp, Tcl_Obj *valuePtr,
		    Tcl_Obj *forestPtr, int kind);
int		Tcl_SetAnnotatedValue(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Obj *valuePtr);
int		Tcl_SetAnnotation(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Obj *forestPtr, int kind);
int		Tcl_LappendAnnotation(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Obj *forestPtr);
int		Tcl_AnnotationPut(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Size keyc, Tcl_Obj *const keyv[], Tcl_Obj *valuePtr);
int		Tcl_AnnotationRemove(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Size keyc, Tcl_Obj *const keyv[]);
int		Tcl_AnnotationMerge(Tcl_Interp *interp, Tcl_Obj *objPtr,
		    Tcl_Obj *parentPtr);

#endif /* TCLANNOT_H */
