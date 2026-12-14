// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <attributes.h>
#include <tinyformat.h>
#include <util/check.h>

#include <bit>
#include <cassert>
#include <cstdint>

std::string CBlockIndex::ToString() const
{
    return strprintf("CBlockIndex(pprev=%p, nHeight=%d, merkle=%s, hashBlock=%s)",
                     pprev, nHeight, hashMerkleRoot.ToString(), GetBlockHash().ToString());
}

void CChain::SetTip(CBlockIndex& block)
{
    CBlockIndex* pindex = &block;
    vChain.resize(pindex->nHeight + 1);
    while (pindex && vChain[pindex->nHeight] != pindex) {
        vChain[pindex->nHeight] = pindex;
        pindex = pindex->pprev;
    }
}

std::vector<uint256> LocatorEntries(const CBlockIndex* index)
{
    int step = 1;
    std::vector<uint256> have;
    if (index == nullptr) return have;

    have.reserve(32);
    while (index) {
        have.emplace_back(index->GetBlockHash());
        if (index->nHeight == 0) break;
        // Exponentially larger steps back, plus the genesis block.
        int height = std::max(index->nHeight - step, 0);
        // Use skiplist.
        index = index->GetAncestor(height);
        if (have.size() > 10) step *= 2;
    }
    return have;
}

CBlockLocator GetLocator(const CBlockIndex* index)
{
    return CBlockLocator{LocatorEntries(index)};
}

const CBlockIndex* CChain::FindFork(const CBlockIndex& index) const
{
    const auto* pindex{&index};
    if (pindex->nHeight > Height())
        pindex = pindex->GetAncestor(Height());
    while (pindex && !Contains(*pindex))
        pindex = pindex->pprev;
    return pindex;
}

CBlockIndex* CChain::FindEarliestAtLeast(int64_t nTime, int height) const
{
    std::pair<int64_t, int> blockparams = std::make_pair(nTime, height);
    std::vector<CBlockIndex*>::const_iterator lower = std::lower_bound(vChain.begin(), vChain.end(), blockparams,
        [](CBlockIndex* pBlock, const std::pair<int64_t, int>& blockparams) -> bool { return pBlock->GetBlockTimeMax() < blockparams.first || pBlock->nHeight < blockparams.second; });
    return (lower == vChain.end() ? nullptr : *lower);
}

/*
 * Skip pointers
 * =============
 *
 * Besides a pointer to its parent (pprev), every block index entry has a pointer to one further
 * ancestor (pskip). Which ancestor that is depends only on the height of the entry. It is chosen
 * such that any ancestor can be reached by following at most 2*floor(log2(H+1))-1 pointers
 * (either pprev or pskip) starting from a block index entry at height H.
 *
 * Arranging the heights into trees
 * --------------------------------
 *
 * Where pskip leads is defined by arranging the heights 0, 1, 2, ... into an (infinite) binary
 * tree, where every subtree spans a range of heights, and for any given parent, the left and
 * right subtree under it span consecutive ranges of equal size, with the parent itself one higher.
 * For the first 31 blocks, the tree is:
 *
 *                                   30
 *                   .---------------'---------------.
 *                   14                              29
 *           .-------'-------.               .-------'-------.
 *           6               13              21              28
 *       .---'---.       .---'---.       .---'---.       .---'---.
 *       2       5       9       12      17      20      24      27
 *     .-'-.   .-'-.   .-'-.   .-'-.   .-'-.   .-'-.   .-'-.   .-'-.
 *     0   1   3   4   7   8   10  11  15  16  18  19  22  23  25  26
 *      (0)     (0)     (0)     (7)     (0)     (15)    (15)    (22)
 *
 * For every internal node in the tree, the left child is the height pskip points to, and the right
 * child is where pprev points to (being exactly one lower). For a leaf H, pskip points to the
 * leftmost leaf under H-1, or, if H-1 is itself a leaf (which pprev already points to), to the
 * leftmost leaf under H-2. Where the pskip of the leaves points is shown in parentheses in the
 * diagram above, under each pair of leaves. The genesis block has no pskip, and the pskip of height
 * 1 points to it, like its pprev.
 *
 * The subtree of a node H is H plus all its direct and indirect children, and its size is the
 * number of heights in it: 1 for a leaf, and one more than twice the size of the subtree of a
 * child otherwise. So every subtree has a size of the form 2^k-1, and spans the heights from
 * H-2^k+2 to H (the node itself). For example the subtree of 21 has size 7, and spans heights 15
 * to 21.
 *
 * Walking the tree (GetAncestor)
 * ------------------------------
 *
 * To get from the block index entry at height H to its ancestor at a lower target height T,
 * follow pskip whenever that does not lead below T, and pprev otherwise. Note that "ancestor"
 * refers to the block tree here, not to the tree of heights described above.
 *
 * This eager strategy is optimal. When pskip leads below T, pprev is the only option. When it does
 * not, following pprev instead cannot get anywhere sooner. For a node with children, pprev enters
 * its right subtree, which a walk can only leave onto the left child (where pskip leads directly)
 * or onto where the lowest leaves in it point (which the walk via pskip reaches no later). For a
 * leaf, pskip leads to the leftmost leaf of a subtree that the walk has to get past, and every way
 * past it starts at that leaf, or at the leaf next to it, whose pskip leads to the same place.
 *
 * The walk boils down to two phases:
 * 1. Unless T is in the subtree of H, walk to a node whose subtree contains T:
 *    1.a. Follow pskip to walk down to the leftmost leaf under H (unless H is a leaf).
 *    1.b. Follow pskip to go from leaf node to leaf node, jumping over ever bigger subtrees that
 *         do not contain T (if any). If H is a leaf whose pskip leads below T, but H-1 is a leaf
 *         too, this starts with following pprev to H-1.
 *    1.c. Follow pprev once to enter the subtree that contains T (if T wasn't reached already).
 * 2. Follow pskip or pprev to perform a binary search to reach T.
 *
 * For example, from 12 to 1:
 *
 *     12 -> 10   pskip, to the left child, the lowest height of the subtree of 12.   (1.a)
 *     10 -> 7    pskip, over the subtree of 9 (heights 7 through 9).                 (1.b)
 *     7 -> 6     pprev, as pskip leads to 0, which is below 1. 6 is the root of      (1.c)
 *                the subtree that 1 is in.
 *     6 -> 2     pskip. 1 is in the subtree of the left child (heights 0 through 2). (2)
 *     2 -> 1     pprev, as pskip leads to 0. 1 is the right child.                   (2)
 *
 * The number of steps
 * -------------------
 *
 * Getting from height H to any lower height T takes at most 2*floor(log2(H+1))-1 steps.
 *
 * To see why, let K = floor(log2(H+1)). A subtree whose heights are all below H has at most H
 * heights, so its size is at most 2^K-1, and the size 2^M-1 of the subtree of H itself is at most
 * 2^(K+1)-1. Every step of phase 2 goes from a subtree of size 2^k-1 into one of size 2^(k-1)-1,
 * so if T is in the subtree of H, the walk takes at most M-1 <= K steps.
 *
 * Otherwise, let 2^L-1 be the size of the subtree that 1.c enters, with L <= K. Phase 2 takes at
 * most L-1 steps, and so do 1.a and 1.b together, as each of their steps is about a different one
 * of the L-1 sizes below 2^L-1: 1.a goes down through subtrees of sizes 2^(M-1)-1, ..., 1 under
 * H, and 1.b jumps over ever bigger subtrees, of size 2^M-1 or more, that are all smaller than
 * the one 1.c enters. (If 1.b starts with pprev from a leaf, that is its only step, and L is at
 * least 2.) With the step of 1.c, that makes at most 2*L-1 <= 2*K-1 steps.
 *
 * The walk from 29 to 1 uses all of that: K is 4, and the walk takes three steps down the
 * subtree of 29 (1.a: to 21, 17 and 15), one onto the root of the subtree that 1 is in (1.c: to
 * 14), and three more down inside it (2: to 6, 2 and 1).
 *
 * A tighter bound also depends on T. With bw(x) the number of bits in x, and
 * N = min(bw(H+1), bw((H+1+bw(H+1)) ^ (T+1))), getting from a height H >= 3 to a lower height T
 * takes at most min(floor(log2(H-T+1)), N-2) + N-1 steps.
 */

namespace {

/**
 * A height, as a node in the tree of heights described above, together with the sizes of the
 * subtrees below its subtree (see m_sizes_below).
 *
 * That is all that is needed to find the nodes of the heights that the pskip and pprev of an
 * entry at this height lead to. So during a walk, only the node of the height that it starts at
 * has to be found from the height alone, which is what the public constructor does.
 */
class TreeNode
{
    //! The height.
    uint32_t m_height;
    //! The size of the subtree of the height.
    uint32_t m_size{0};
    /**
     * The sizes of the subtrees below the subtree of the height, as a set of bits: the bit for a
     * subtree is its size plus one.
     *
     * The heights 0 through height always form a stack of entire subtrees: the subtree of height
     * on top, below it the subtree whose root is the next height down, and so on until the genesis
     * block. For example, the heights 0 through 26 are the subtrees of 26 (only 26 itself), 25
     * (only 25 itself), 24 (heights 22 through 24), 21 (heights 15 through 21) and 14 (heights 0
     * through 14), of sizes 1, 1, 3, 7 and 15, so this is 0b11110 for 26. For 28, whose subtree
     * (heights 22 through 28) has the subtrees of 21 and 14 below it, it is 0b11000.
     *
     * Going down the stack, every subtree is larger than the one above it, except that the second
     * one can be as large as the first (the sizes form what is known as the skew binary
     * representation of height+1). So the subtrees below the top one all have different sizes.
     */
    uint32_t m_sizes_below{0};

    TreeNode(uint32_t height, uint32_t size, uint32_t sizes_below)
        : m_height{height}, m_size{size}, m_sizes_below{sizes_below} {}

public:
    /** Find the node of a height. */
    explicit TreeNode(uint32_t height) : m_height{height}
    {
        // Descend from the root of the smallest subtree that starts at the genesis block and
        // contains the height, until the node of the height itself. That subtree has size 2^k-1,
        // with k the number of bits in height+1.
        m_size = ~uint32_t{0} >> std::countl_zero(height + 1);
        // The lowest height of the current subtree.
        uint32_t start{0};
        while (height != start + m_size - 1) {
            // Not the root of the current subtree, so continue in its left or in its right
            // subtree, which both have half its size (rounded down).
            m_size >>= 1;
            // The right subtree starts above the heights of the left one, which is then one of
            // the subtrees below. Which of the two it is, is hard to predict, so this is written
            // in a form that both gcc and clang compile without a branch.
            const bool right{height >= start + m_size};
            m_sizes_below = right ? m_sizes_below | (m_size + 1) : m_sizes_below;
            start = right ? start + m_size : start;
        }
    }

    /** The height. */
    uint32_t Height() const { return m_height; }

    /** The left child, the root of the left subtree. Not for leaves. */
    TreeNode LeftChild() const
    {
        // The left child is below this height and the heights of the right subtree, which has
        // half the size of this subtree (rounded down), like the left one. The left subtree has
        // the same subtrees below it as the subtree of this node.
        const uint32_t child_size{m_size >> 1};
        return {m_height - 1 - child_size, child_size, m_sizes_below};
    }

    /** The right child, the root of the right subtree. Not for leaves. */
    TreeNode RightChild() const
    {
        // The right child is the height just below this one. The right subtree also has the left
        // subtree, of the same size, below it.
        const uint32_t child_size{m_size >> 1};
        return {m_height - 1, child_size, m_sizes_below | (child_size + 1)};
    }

    /**
     * The root of the subtree just below the subtree of this node. Not for the nodes whose
     * subtree starts at the genesis block, which have nothing below their subtree.
     */
    TreeNode RootBelow() const
    {
        // That is the height just below the lowest height of the subtree of this node. Its
        // subtree is the smallest one of the subtrees below, which the lowest bit stands for (its
        // size plus one), and has the other ones below it.
        const uint32_t others{m_sizes_below & (m_sizes_below - 1)};
        return {m_height - m_size, m_sizes_below - others - 1, others};
    }

    /** The leftmost leaf under this node, the lowest height of its subtree. */
    TreeNode LeftmostLeaf() const { return {m_height + 1 - m_size, 1, m_sizes_below}; }

    /** Whether this node, which must be a leaf, is the right leaf of its pair. */
    bool IsRightLeaf() const
    {
        // That is the case if the subtree below it is a leaf too: the left leaf of the pair. A
        // leaf has size 1, so its bit is 2.
        return (m_sizes_below & 2) != 0;
    }

    /**
     * The node of the height that the pprev of an entry at this height leads to. Not for the
     * genesis block, which has no pprev.
     */
    TreeNode Prev() const
    {
        // That is the height just below this one: the right child if this node has children, and
        // the root of the subtree below if it is a leaf.
        return m_size > 1 ? RightChild() : RootBelow();
    }

    /** The node of the height that the pskip of an entry at this height leads to. */
    TreeNode Skip() const
    {
        // If this node has children, its left child.
        if (m_size > 1) return LeftChild();
        // A leaf. Both leaves of a pair lead to the same height, so start from the left leaf.
        const TreeNode left_leaf{IsRightLeaf() ? RootBelow() : *this};
        // The lowest pair has nothing below it. The pskip of its right leaf leads to its left
        // leaf, the genesis block, which has no pskip itself.
        if (left_leaf.m_sizes_below == 0) return left_leaf;
        // Otherwise, jump over the subtree below the pair, to its lowest height.
        return left_leaf.RootBelow().LeftmostLeaf();
    }
};

/**
 * Find the ancestor at the given height of an entry, and the number of pointers followed to get
 * there. This is always inlined, so that GetAncestor does not pay for counting the steps.
 */
ALWAYS_INLINE std::pair<const CBlockIndex*, int> FindAncestor(const CBlockIndex& start, int height)
{
    if (height > start.nHeight || height < 0) {
        return {nullptr, 0};
    }
    if (height == start.nHeight) return {&start, 0};

    // Walk down from the start entry, following pskip whenever that does not lead below the
    // requested height, and pprev otherwise. See the explanation of skip pointers above.
    const CBlockIndex* walk{&start};
    const auto target{uint32_t(height)};
    // Keep track of the node of the height that the walk is at. It tells where pskip leads without
    // looking at the entry that pskip points to, which would mean accessing the memory of entries
    // that the walk never goes through.
    TreeNode node{uint32_t(start.nHeight)};
    int steps{0};
    while (node.Height() > target) {
        const TreeNode skip{node.Skip()};
        // Entries on which BuildSkip was not called have no pskip. Always follow pprev for those.
        if (skip.Height() >= target && walk->pskip != nullptr) {
            walk = walk->pskip;
            node = skip;
        } else {
            assert(walk->pprev);
            walk = walk->pprev;
            node = node.Prev();
        }
        ++steps;
    }
    return {walk, steps};
}

} // namespace

int GetSkipHeight(int height)
{
    assert(height >= 0);
    return TreeNode{uint32_t(height)}.Skip().Height();
}

std::pair<const CBlockIndex*, int> CBlockIndex::GetAncestorWithSteps(int height) const
{
    return FindAncestor(*this, height);
}

const CBlockIndex* CBlockIndex::GetAncestor(int height) const
{
    return FindAncestor(*this, height).first;
}

CBlockIndex* CBlockIndex::GetAncestor(int height)
{
    return const_cast<CBlockIndex*>(static_cast<const CBlockIndex*>(this)->GetAncestor(height));
}

void CBlockIndex::BuildSkip()
{
    if (pprev)
        pskip = pprev->GetAncestor(GetSkipHeight(nHeight));
}

arith_uint256 GetBitsProof(uint32_t bits)
{
    arith_uint256 bnTarget;
    bool fNegative;
    bool fOverflow;
    bnTarget.SetCompact(bits, &fNegative, &fOverflow);
    if (fNegative || fOverflow || bnTarget == 0)
        return 0;
    // We need to compute 2**256 / (bnTarget+1), but we can't represent 2**256
    // as it's too large for an arith_uint256. However, as 2**256 is at least as large
    // as bnTarget+1, it is equal to ((2**256 - bnTarget - 1) / (bnTarget+1)) + 1,
    // or ~bnTarget / (bnTarget+1) + 1.
    return (~bnTarget / (bnTarget + 1)) + 1;
}

int64_t GetBlockProofEquivalentTime(const CBlockIndex& to, const CBlockIndex& from, const CBlockIndex& tip, const Consensus::Params& params)
{
    arith_uint256 r;
    int sign = 1;
    if (to.nChainWork > from.nChainWork) {
        r = to.nChainWork - from.nChainWork;
    } else {
        r = from.nChainWork - to.nChainWork;
        sign = -1;
    }
    r = r * arith_uint256(params.nPowTargetSpacing) / GetBlockProof(tip);
    if (r.bits() > 63) {
        return sign * std::numeric_limits<int64_t>::max();
    }
    return sign * int64_t(r.GetLow64());
}

/** Find the last common ancestor two blocks have.
 *  Both pa and pb must be non-nullptr. */
const CBlockIndex* LastCommonAncestor(const CBlockIndex* pa, const CBlockIndex* pb) {
    // First rewind to the last common height (the forking point cannot be past one of the two).
    if (pa->nHeight > pb->nHeight) {
        pa = pa->GetAncestor(pb->nHeight);
    } else if (pb->nHeight > pa->nHeight) {
        pb = pb->GetAncestor(pa->nHeight);
    }
    while (pa != pb) {
        // Jump back until pa and pb have a common "skip" ancestor.
        while (pa->pskip != pb->pskip) {
            // This logic relies on the property that equal-height blocks have equal-height skip
            // pointers.
            Assume(pa->nHeight == pb->nHeight);
            Assume(pa->pskip->nHeight == pb->pskip->nHeight);
            pa = pa->pskip;
            pb = pb->pskip;
        }
        // At this point, pa and pb are different, but have equal pskip. The forking point lies in
        // between pa/pb on the one end, and pa->pskip/pb->pskip on the other end.
        pa = pa->pprev;
        pb = pb->pprev;
    }
    return pa;
}
