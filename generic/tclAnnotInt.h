/*
 * tclAnnotInt.h --
 *
 *	Déclarations internes partagées entre les fichiers des annotations
 *	(tclAnnotObj.c, tclAnnotNotes.c,
 *	tclTypeCompact.c). Engendré par le découpage : ce qui
 *	était statique et traverse un fichier y devient MODULE_SCOPE.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#ifndef TCLANNOTINT_H
#define TCLANNOTINT_H

/* Variables propres au thread sans Tcl_GetThreadData (cases des valeurs
 * annotées, chemins gardés des cases). */
#if defined(_MSC_VER)
#  define SELF_TLS __declspec(thread)
#elif defined(__GNUC__) || defined(__clang__)
#  define SELF_TLS __thread
#endif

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

#define TclIsCompact(v) ((v) != NULL && (v)->typePtr == &tclCompactListType)

#define TclIsCompactElem(v) ((v) != NULL && (v)->typePtr == &tclCompactElemType)

#define TclIsAnnotated(o) ((o)->typePtr == &tclAnnotatedObjType)

enum { CN_PROD = 0, CN_INT, CN_UINT, CN_FLT };

typedef struct CNode {
    int kind;
    int size;			/* scalaire : octets (1, 2, 4, 8) */
    size_t off;			/* décalage dans la case de l'élément */
    int nchild;			/* produit : nombre de champs */
    int nscal;			/* scalaires du sous-arbre */
    int nsub;			/* noeuds du sous-arbre, lui compris */
    const char *name;		/* champ (pour la disposition), ou NULL */
    int isList;			/* produit : 1 si c'est une liste de taille
				 * fixe list(n).T (n enfants identiques,
				 * disposés comme un tableau C T[n]) */
    int index;			/* élément d'une telle liste : son rang, sinon
				 * -1 */
} CNode;

struct TclCompactLayout {
    size_t refCount;
    size_t size, align;
    int nnodes;
    CNode node[1];		/* préordre */
};

typedef struct TclCompactBuf {
    /* public (tclCompact.h) */
    unsigned char *data;
    Tcl_Size n;
    size_t stride;
    const char *elemType;	/* nom du type des éléments */
    /* privé */
    size_t refCount;
    Tcl_Size cap;
    TclType *et;
    TclCompactLayout *lay;
    int norm;			/* type {-compact} : les nombres sont normalisés
				 * (écrits sous leur forme canonique) au lieu
				 * de refuser la forme compacte */
} TclCompactBuf;

#define COMPACT_BUF(o) ((TclCompactBuf *) (o)->internalRep.twoPtrValue.ptr1)

MODULE_SCOPE const Tcl_ObjType tclTypeRefObjType;
MODULE_SCOPE RefData *
TclAnnotRefData(Tcl_Interp *interp);
MODULE_SCOPE Tcl_Obj *
TclAnnotTypeRefObj(Tcl_Interp *interp, TclType *tp, int variant);
MODULE_SCOPE const Tcl_ObjType tclAnnotatedObjType;
MODULE_SCOPE const Tcl_ObjType tclCompactListType;
MODULE_SCOPE const Tcl_ObjType tclObjViewType;
MODULE_SCOPE const Tcl_ObjType tclCompactViewType;
MODULE_SCOPE const Tcl_ObjType tclCompactElemType;
MODULE_SCOPE Tcl_Obj *
TclAnnotNotesJoined(Tcl_Obj *notes);
MODULE_SCOPE int
TclAnnotIsTypeRef(Tcl_Obj *tPtr);
MODULE_SCOPE void
TclAnnotSplitT(Tcl_Obj *p2, Tcl_Obj **tPtrPtr, Tcl_Obj **nPtrPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotStateObj(Tcl_Obj *tPtr, Tcl_Obj *nPtr);
MODULE_SCOPE TclType *
TclAnnotFastListType(Tcl_Obj *aPtr, Tcl_Obj **vPtr);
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
MODULE_SCOPE Tcl_Obj *
TclCompactDecodeScalar(const CNode *nd, const unsigned char *p);
MODULE_SCOPE Tcl_Obj *
TclCompactPart(TclCompactBuf *b, size_t cell, int node);

#endif /* TCLANNOTINT_H */
