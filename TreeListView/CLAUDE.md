# TreeListView

How to build and test is in the root `CLAUDE.md`.

`TreeListView`: tree+columns control registered as window class `WC_TreeListView`, with an opaque `HTLITEM` handle API in the style of common controls.

Column 0 is drawn by the control (`DrawColumn0`, at `CDDS_ITEMPOSTPAINT`), but only while the list view handles `WM_PAINT`, `WM_PRINTCLIENT` or `LVM_CREATEDRAGIMAGE` (`m_Painting`). When the mouse rests on a row the list view also sends custom draw outside of painting, to measure column 0 for its tip, with no item state and zero colors: drawing then left a black cell (in either mode) until the next paint. Posted mouse messages don't bring it about; it takes the real pointer.
