/*
 * tclAnnotInt.h --
 *
 *	Déclarations internes partagées entre les fichiers des annotations
 *	(tclAnnotObj.c, tclAnnotNotes.c, tclTypeCompact.c,
 *	tclTypeCollections.c, tclTypeRegisterOps.c). Engendré par le
 *	découpage : ce qui était statique et traverse un fichier y devient
 *	MODULE_SCOPE.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#ifndef TCLANNOTINT_H
#define TCLANNOTINT_H

/* Lectures de l'état {T, N}, en ligne : elles servent à chaque élément lu
 * dans une collection typée (tclTypeCollections.c). */
MODULE_SCOPE const Tcl_ObjType tclAnnotStateObjType;
MODULE_SCOPE const Tcl_ObjType tclTypeRefObjType;

/*
 * Le T résolu ("typeref") : (TclType *, variante + 1). L'état {T, N}
 * ("annotState") : (T, N).
 */
#define TYPEREF_IR_TP(ir)	((TclType *) (ir)->twoPtrValue.ptr1)
#define TYPEREF_IR_VARIANT(ir)	((int) (intptr_t) (ir)->twoPtrValue.ptr2 - 1)
#define TYPEREF_TP(t)		TYPEREF_IR_TP(&(t)->internalRep)
#define TYPEREF_VARIANT(t)	TYPEREF_IR_VARIANT(&(t)->internalRep)
#define TYPEREF_IR_SET(ir, tp, variant) \
	((ir)->twoPtrValue.ptr1 = (void *) (tp), \
	 (ir)->twoPtrValue.ptr2 = (void *) (intptr_t) ((variant) + 1))
#define ANNOTSTATE_IR_T(ir)	((Tcl_Obj *) (ir)->twoPtrValue.ptr1)
#define ANNOTSTATE_IR_N(ir)	((Tcl_Obj *) (ir)->twoPtrValue.ptr2)
#define ANNOTSTATE_IR_SET(ir, t, n) \
	((ir)->twoPtrValue.ptr1 = (t), (ir)->twoPtrValue.ptr2 = (n))
#define ANNOTSTATE_T(st)	ANNOTSTATE_IR_T(&(st)->internalRep)
#define ANNOTSTATE_N(st)	ANNOTSTATE_IR_N(&(st)->internalRep)

static inline int
TclAnnotIsTypeRef(Tcl_Obj *tPtr)
{
    return tPtr != NULL && Tcl_FetchInternalRep(tPtr, &tclTypeRefObjType) != NULL;
}

/* ptr2 -> (T, N) ; N reste NULL sans note. */
static inline void
TclAnnotSplitT(Tcl_Obj *p2, Tcl_Obj **tPtrPtr, Tcl_Obj **nPtrPtr)
{
    Tcl_ObjInternalRep *ir = Tcl_FetchInternalRep(p2, &tclAnnotStateObjType);

    if (ir != NULL) {
	*tPtrPtr = ANNOTSTATE_IR_T(ir);
	*nPtrPtr = ANNOTSTATE_IR_N(ir);
    } else {
	*tPtrPtr = p2;
	*nPtrPtr = NULL;
    }
}

/*
 * La vue logique d'une valeur annotée : contenu V, T (texte brut ou
 * typeref), notes N. Les lecteurs passent par elle, jamais par la
 * représentation : elle restera la même quand la valeur sera faite de deux
 * enveloppes (annotation, type). NULL si la valeur n'est pas annotée.
 */
MODULE_SCOPE const Tcl_ObjType tclAnnotatedObjType;
MODULE_SCOPE const Tcl_ObjType tclTypedObjType;

typedef struct TclAnnotView {
    Tcl_Obj *v, *t, *n;
} TclAnnotView;

static inline TclAnnotView *
TclAnnotGetView(Tcl_Obj *o, TclAnnotView *view)
{
    if (o->typePtr == &tclTypedObjType) {		/* Typé(V) */
	view->v = TCL_ANNOT_V(o);
	view->t = TCL_ANNOT_S(o);
	view->n = NULL;
	return view;
    }
    if (o->typePtr != &tclAnnotatedObjType) {
	if (o->typePtr == &tclWordObjType) {
	    /* l'enveloppe de mot (TIP 1 § 3.8) : vue comme une annotation
	     * brute, la tête en T (les lecteurs des options de type) */
	    view->v = TCL_WORD_CONTENT(o);
	    view->t = TCL_WORD_HEAD(o);
	    view->n = NULL;
	    return view;
	}
	return NULL;
    }
    view->v = TCL_ANNOT_V(o);
    TclAnnotSplitT(TCL_ANNOT_S(o), &view->t, &view->n);
    if (view->v->typePtr == &tclTypedObjType && (view->t == NULL
	    || view->t->typePtr == &tclTypeRefObjType)) {
	view->t = TCL_ANNOT_S(view->v);
	/* Annot(Typé(V)) : une valeur typée et notée (notes, ou options de
	 * mot en attente : elles portent sur la valeur entière) */
	view->v = TCL_ANNOT_V(view->v);
    }
    return view;
}

static inline void
TclAnnotViewTN(const TclAnnotView *view, Tcl_Obj **tPtr, Tcl_Obj **nPtr)
{
    *tPtr = view->t;
    *nPtr = view->n;
}

/*
 * Une valeur typée sans annotation (Typé(V)) : son typeref, ou NULL ; et son
 * contenu V. Les chemins rapides passent par là.
 */
static inline Tcl_Obj *
TclTypedRef(Tcl_Obj *o)
{
    return (o->typePtr == &tclTypedObjType) ? TCL_ANNOT_S(o) : NULL;
}
#define TclTypedContent(o)	TCL_ANNOT_V(o)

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

/* Une valeur annotée : une enveloppe d'annotation ou de type (Typé(V)). */
#define TclIsAnnotated(o) ((o)->typePtr == &tclAnnotatedObjType \
	|| (o)->typePtr == &tclTypedObjType || (o)->typePtr == &tclWordObjType)
				/* l'enveloppe de mot : même disposition qu'une
				 * annotation brute (TIP 1 § 3.8) */

#define TclAnnotIsSettled(o) ((o)->typePtr == &tclTypedObjType)

enum { ANN_TYPE, ANN_VARIANT, ANN_UNKNOWN, ANN_LOCAL, ANN_BAD };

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
MODULE_SCOPE Tcl_Obj *
TclAnnotStateObj(Tcl_Obj *tPtr, Tcl_Obj *nPtr);
MODULE_SCOPE Tcl_Obj **
TclAnnotSelfCell(Tcl_Obj *aPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotWrapElem(Tcl_Obj *e, TclType *et, int variant);
MODULE_SCOPE int
TclAnnotPlainScalarElem(const TclType *et);
MODULE_SCOPE int
TclAnnotBareLoopElem(const TclType *et);
MODULE_SCOPE TclType *
TclAnnotFastListType(Tcl_Obj *aPtr, Tcl_Obj **vPtr);
MODULE_SCOPE Tcl_Size
TclAnnotListLength(Tcl_Obj *aPtr);
MODULE_SCOPE int
TclAnnotListIndex(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size index,
	Tcl_Obj **elemPtr);
MODULE_SCOPE int
TclAnnotListGetElements(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size *objcPtr,
	Tcl_Obj ***objvPtr);
MODULE_SCOPE int
TclAnnotListSlice(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size from, Tcl_Size to,
	Tcl_Obj **newPtr);
MODULE_SCOPE int
TclAnnotListReverse(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Obj **newPtr);
MODULE_SCOPE int
TclAnnotListReplace(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size first,
	Tcl_Size numToDelete, Tcl_Size numToInsert, Tcl_Obj *const insertObjs[]);
MODULE_SCOPE Tcl_Obj *
TclAnnotListSetElement(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size indexCount,
	Tcl_Obj *const indexArray[], Tcl_Obj *valueObj);
MODULE_SCOPE int
TclAnnotListIn(Tcl_Interp *interp, Tcl_Obj *valuePtr, Tcl_Obj *aPtr, int *resPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotMake(Tcl_Obj *vPtr, Tcl_Obj *tPtr);
MODULE_SCOPE Tcl_Obj *
TclTypeNormContent(TclType *tp, int variant, Tcl_Obj *v);
MODULE_SCOPE TclTypeKind
TclAnnotEffectiveKind(const TclType *tp, int variant, Tcl_Obj *content);
MODULE_SCOPE int
TclAnnotClassify(Tcl_Interp *interp, Tcl_Obj *textObj, const TclType *ctx,
	TclType **tpPtr, int *variantPtr);
MODULE_SCOPE Tcl_Obj *
TclAnnotPendingOfEx(Tcl_Obj *objPtr, int withCleared, int all);
MODULE_SCOPE Tcl_Obj *
TclAnnotNotesParse(Tcl_Interp *interp, Tcl_Obj *textObj);
MODULE_SCOPE Tcl_Obj *
TclAnnotNoteLeafText(Tcl_Obj *leaf);
MODULE_SCOPE Tcl_Size	TclAnnotLegacyAt(const char *text, Tcl_Size len);
MODULE_SCOPE void	TclAnnotLegacyQualifiedError(Tcl_Interp *interp,
			    const char *text, Tcl_Size len, Tcl_Size slash);
MODULE_SCOPE void	TclAnnotLegacyAtError(Tcl_Interp *interp, const char *text,
			    Tcl_Size len, Tcl_Size at);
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
