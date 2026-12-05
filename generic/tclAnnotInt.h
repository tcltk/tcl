/*
 * tclAnnotInt.h --
 *
 *	Déclarations internes partagées entre les fichiers des annotations
 *	(tclAnnotObj.c, tclAnnotNotes.c). Engendré par le découpage : ce qui
 *	était statique et traverse un fichier y devient MODULE_SCOPE.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#ifndef TCLANNOTINT_H
#define TCLANNOTINT_H

typedef struct RefData {
    Tcl_HashTable refs;		/* "%p/%d" -> Tcl_Obj* (compté) */
    Tcl_Obj **fresh;		/* v16m : valeurs annotées par un mot, en
				 * attente de la fin de la commande qui les
				 * reçoit (comptées) */
    Tcl_Size nFresh, capFresh;
    Tcl_Obj *handOff;		/* v18h : le résultat de annotate : il
				 * survit à la fin de sa propre commande et
				 * expire avec celle qui le reçoit (non
				 * compté, comparé par adresse) */
} RefData;

MODULE_SCOPE RefData *
TclAnnotRefData(Tcl_Interp *interp);
MODULE_SCOPE const Tcl_ObjType tclAnnotatedObjType;
MODULE_SCOPE Tcl_Obj *
TclAnnotNotesJoined(Tcl_Obj *notes);
MODULE_SCOPE int
TclAnnotIsTypeRef(Tcl_Obj *tPtr);
MODULE_SCOPE void
TclAnnotSplitT(Tcl_Obj *p2, Tcl_Obj **tPtrPtr, Tcl_Obj **nPtrPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotStateObj(Tcl_Obj *tPtr, Tcl_Obj *nPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotMake(Tcl_Obj *vPtr, Tcl_Obj *tPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotPendingOfEx(Tcl_Obj *objPtr, int withCleared, int all);
MODULE_SCOPE Tcl_Obj *
TclAnnotNotesParse(Tcl_Interp *interp, Tcl_Obj *textObj);
MODULE_SCOPE Tcl_Obj *
TclAnnotNoteLeafText(Tcl_Obj *leaf);
MODULE_SCOPE int
TclAnnotatePublicObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclAnnotatedObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclNoteObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);

#endif /* TCLANNOTINT_H */
