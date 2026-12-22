using GridOverlay.Models;

namespace GridOverlay.Services;

/// <summary>
/// Manages dynamic NxM grid occupancy, cell spanning (expand/shrink in all 4 directions), and collision checks per board.
/// </summary>
public static class GridLayoutHelper
{
    public static bool CanPlace(BoardConfig board, int row, int col, int rowSpan, int colSpan, string? ignoreTileId = null)
    {
        if (row < 0 || col < 0 || rowSpan < 1 || colSpan < 1) return false;
        if (row + rowSpan > board.GridRows || col + colSpan > board.GridColumns) return false;

        foreach (var t in board.Tiles)
        {
            if (t.IsFreePositioned || t.Id == ignoreTileId) continue;
            if (t.Overlaps(row, col, rowSpan, colSpan)) return false;
        }
        return true;
    }

    public static bool CanExpandRight(BoardConfig board, TileItem tile) =>
        CanPlace(board, tile.Row, tile.Col, tile.RowSpan, tile.ColSpan + 1, tile.Id);

    public static bool CanExpandLeft(BoardConfig board, TileItem tile) =>
        CanPlace(board, tile.Row, tile.Col - 1, tile.RowSpan, tile.ColSpan + 1, tile.Id);

    public static bool CanShrinkWidth(TileItem tile) => tile.ColSpan > 1;

    public static bool CanExpandDown(BoardConfig board, TileItem tile) =>
        CanPlace(board, tile.Row, tile.Col, tile.RowSpan + 1, tile.ColSpan, tile.Id);

    public static bool CanExpandUp(BoardConfig board, TileItem tile) =>
        CanPlace(board, tile.Row - 1, tile.Col, tile.RowSpan + 1, tile.ColSpan, tile.Id);

    public static bool CanShrinkHeight(TileItem tile) => tile.RowSpan > 1;

    public static bool TryExpandRight(BoardConfig board, TileItem tile)
    {
        if (!CanExpandRight(board, tile)) return false;
        tile.ColSpan++;
        tile.CustomWidth = null;
        return true;
    }

    public static bool TryExpandLeft(BoardConfig board, TileItem tile)
    {
        if (!CanExpandLeft(board, tile)) return false;
        tile.Col--;
        tile.ColSpan++;
        tile.CustomWidth = null;
        return true;
    }

    public static bool TryShrinkWidth(TileItem tile)
    {
        if (!CanShrinkWidth(tile)) return false;
        tile.ColSpan--;
        tile.CustomWidth = null;
        return true;
    }

    public static bool TryExpandDown(BoardConfig board, TileItem tile)
    {
        if (!CanExpandDown(board, tile)) return false;
        tile.RowSpan++;
        tile.CustomHeight = null;
        return true;
    }

    public static bool TryExpandUp(BoardConfig board, TileItem tile)
    {
        if (!CanExpandUp(board, tile)) return false;
        tile.Row--;
        tile.RowSpan++;
        tile.CustomHeight = null;
        return true;
    }

    public static bool TryShrinkHeight(TileItem tile)
    {
        if (!CanShrinkHeight(tile)) return false;
        tile.RowSpan--;
        tile.CustomHeight = null;
        return true;
    }

    public static bool IsCellOccupied(List<TileItem> tiles, int row, int col)
    {
        return tiles.Any(t => !t.IsFreePositioned && t.Occupies(row, col));
    }

    public static (int Row, int Col)? FindFirstFreeCell(BoardConfig board)
    {
        for (int r = 0; r < board.GridRows; r++)
            for (int c = 0; c < board.GridColumns; c++)
                if (!IsCellOccupied(board.Tiles, r, c))
                    return (r, c);
        return null;
    }
}
