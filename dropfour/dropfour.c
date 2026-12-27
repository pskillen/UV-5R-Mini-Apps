#include "app/userapp.h"

#define APP_VERSION "1.0"

#define COLS 7
#define ROWS 6
#define AI_DEPTH 4

#define C_BOARD  RGB565(20, 75, 195)
#define C_EMPTY  RGB565(12, 18, 32)
#define C_P1     RGB565(255, 215, 0)
#define C_P2     RGB565(235, 45, 45)
#define C_WIN    RGB565(255, 255, 255)
#define C_DARK   RGB565(0, 0, 0)

static uint8_t  s_board[ROWS][COLS];
static uint8_t  s_win[ROWS][COLS];
static uint8_t  s_cursor;
static uint8_t  s_turn;      /* 1 = Yellow (Player 1), 2 = Red (AI or Player 2) */
static uint8_t  s_winner;    /* 0 = playing, 1 = P1, 2 = P2, 3 = draw */
static bool     s_two_player;
static bool     s_redraw;
static bool     s_full_draw;
static bool     s_cpu_wait;
static uint32_t s_cpu_at;
static uint8_t  s_score1;
static uint8_t  s_score2;

static const uint8_t s_col_order[COLS] = { 3, 2, 4, 1, 5, 0, 6 };

static void draw_disc(uint8_t cx, uint8_t cy, uint16_t col, bool mark)
{
	ST7735S_FillRect(cx + 2, cy,     9, 11, col);
	ST7735S_FillRect(cx,     cy + 2, 13, 7, col);
	ST7735S_FillRect(cx + 1, cy + 1, 11, 9, col);
	if (mark) {
		ST7735S_FillRect(cx + 4, cy + 3, 5, 5, C_WIN);
	}
}

static void reset_game(void)
{
	int r, c;
	for (r = 0; r < ROWS; r++) {
		for (c = 0; c < COLS; c++) {
			s_board[r][c] = 0;
			s_win[r][c] = 0;
		}
	}
	s_cursor = 3;
	s_turn = 1;
	s_winner = 0;
	s_cpu_wait = false;
	s_full_draw = true;
	s_redraw = true;
}

static int find_row(int col)
{
	int r;
	if (col < 0 || col >= COLS) return -1;
	for (r = ROWS - 1; r >= 0; r--) {
		if (s_board[r][col] == 0) return r;
	}
	return -1;
}

static bool check_win(uint8_t p, bool mark)
{
	static const int8_t dr[4] = { 0, 1, 1, 1 };
	static const int8_t dc[4] = { 1, 0, 1, -1 };
	int r, c, d, k;
	for (r = 0; r < ROWS; r++) {
		for (c = 0; c < COLS; c++) {
			if (s_board[r][c] != p) continue;
			for (d = 0; d < 4; d++) {
				int r3 = r + 3 * dr[d];
				int c3 = c + 3 * dc[d];
				if (r3 < 0 || r3 >= ROWS || c3 < 0 || c3 >= COLS) continue;
				if (s_board[r + dr[d]][c + dc[d]] == p &&
				    s_board[r + 2 * dr[d]][c + 2 * dc[d]] == p &&
				    s_board[r3][c3] == p) {
					if (mark) {
						for (k = 0; k < 4; k++) {
							s_win[r + k * dr[d]][c + k * dc[d]] = 1;
						}
					}
					return true;
				}
			}
		}
	}
	return false;
}

static bool board_full(void)
{
	int c;
	for (c = 0; c < COLS; c++) {
		if (s_board[0][c] == 0) return false;
	}
	return true;
}

static int score_window(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
	int ai = (a == 2) + (b == 2) + (c == 2) + (d == 2);
	int hu = (a == 1) + (b == 1) + (c == 1) + (d == 1);
	int em = 4 - ai - hu;

	if (ai == 4) return 10000;
	if (hu == 4) return -10000;
	if (ai == 3 && em == 1) return 18;
	if (ai == 2 && em == 2) return 4;
	if (hu == 3 && em == 1) return -22;
	if (hu == 2 && em == 2) return -5;
	return 0;
}

static int eval_board(void)
{
	int r, c, score = 0;

	for (r = 0; r < ROWS; r++) {
		if (s_board[r][3] == 2) score += 6;
		else if (s_board[r][3] == 1) score -= 6;
	}

	for (r = 0; r < ROWS; r++) {
		for (c = 0; c < COLS - 3; c++) {
			score += score_window(s_board[r][c], s_board[r][c + 1],
			                      s_board[r][c + 2], s_board[r][c + 3]);
		}
	}
	for (c = 0; c < COLS; c++) {
		for (r = 0; r < ROWS - 3; r++) {
			score += score_window(s_board[r][c], s_board[r + 1][c],
			                      s_board[r + 2][c], s_board[r + 3][c]);
		}
	}
	for (r = 0; r < ROWS - 3; r++) {
		for (c = 0; c < COLS - 3; c++) {
			score += score_window(s_board[r][c], s_board[r + 1][c + 1],
			                      s_board[r + 2][c + 2], s_board[r + 3][c + 3]);
		}
	}
	for (r = 3; r < ROWS; r++) {
		for (c = 0; c < COLS - 3; c++) {
			score += score_window(s_board[r][c], s_board[r - 1][c + 1],
			                      s_board[r - 2][c + 2], s_board[r - 3][c + 3]);
		}
	}
	return score;
}

static int minimax(int depth, int alpha, int beta, bool maximizing)
{
	if (check_win(2, false)) return 10000 + depth * 100;
	if (check_win(1, false)) return -10000 - depth * 100;
	if (board_full()) return 0;
	if (depth == 0) return eval_board();

	int i;
	if (maximizing) {
		int best = -30000;
		for (i = 0; i < COLS; i++) {
			int c = s_col_order[i];
			int r = find_row(c);
			if (r < 0) continue;
			s_board[r][c] = 2;
			int val = minimax(depth - 1, alpha, beta, false);
			s_board[r][c] = 0;
			if (val > best) best = val;
			if (best > alpha) alpha = best;
			if (alpha >= beta) break;
		}
		return best;
	} else {
		int best = 30000;
		for (i = 0; i < COLS; i++) {
			int c = s_col_order[i];
			int r = find_row(c);
			if (r < 0) continue;
			s_board[r][c] = 1;
			int val = minimax(depth - 1, alpha, beta, true);
			s_board[r][c] = 0;
			if (val < best) best = val;
			if (best < beta) beta = best;
			if (alpha >= beta) break;
		}
		return best;
	}
}

static int cpu_pick_col(void)
{
	int i, best_col = -1, best_val = -30000;

	for (i = 0; i < COLS; i++) {
		int c = s_col_order[i];
		int r = find_row(c);
		if (r < 0) continue;
		s_board[r][c] = 2;
		if (check_win(2, false)) { s_board[r][c] = 0; return c; }
		s_board[r][c] = 0;
	}

	for (i = 0; i < COLS; i++) {
		int c = s_col_order[i];
		int r = find_row(c);
		if (r < 0) continue;
		s_board[r][c] = 2;
		int val = minimax(AI_DEPTH, -30000, 30000, false);
		s_board[r][c] = 0;
		if (val > best_val || (val == best_val && Random(3) == 0)) {
			best_val = val;
			best_col = c;
		}
	}
	return best_col;
}

static void drop_piece(int col)
{
	int r = find_row(col);
	if (r < 0) {
		RADIO_Beep(300, 40);
		return;
	}
	s_board[r][col] = s_turn;
	s_cursor = (uint8_t)col;

	if (check_win(s_turn, true)) {
		s_winner = s_turn;
		if (s_turn == 1 && s_score1 < 99) s_score1++;
		if (s_turn == 2 && s_score2 < 99) s_score2++;
		RADIO_Beep(s_turn == 1 ? 1400 : 500, 120);
	} else if (board_full()) {
		s_winner = 3;
		RADIO_Beep(700, 100);
	} else {
		RADIO_Beep(s_turn == 1 ? 950 : 750, 30);
		s_turn = (s_turn == 1) ? 2 : 1;
		if (!s_two_player && s_turn == 2) {
			s_cpu_wait = true;
			s_cpu_at = gAppsUptimeMs + 220;
		}
	}
	s_redraw = true;
}

static void draw_screen(void)
{
	int r, c;
	char hdr[16];
	char *p = Put(hdr, s_two_player ? "2P " : "AI ");
	p = PutInt(p, s_score1);
	p = Put(p, "-");
	PutInt(p, s_score2);

	if (s_full_draw) {
		Clear("DROP FOUR", "");
		s_full_draw = false;
	}

	/* Score in title bar safely left of the battery indicator */
	ST7735S_FillRect(60, 1, 38, 9, COLOR_BG);
	UI_PrintString(hdr, 62, 2, COLOR_DIM, COLOR_BG, 1);

	/* Column selector 1..7 */
	ST7735S_FillRect(0, 13, 128, 12, COLOR_BG);
	for (c = 0; c < COLS; c++) {
		uint8_t x = (uint8_t)(5 + c * 17);
		char num[2];
		num[0] = (char)('1' + c);
		num[1] = 0;
		bool sel = (s_winner == 0 && c == s_cursor);
		uint16_t bg = sel ? (s_turn == 1 ? C_P1 : C_P2) : COLOR_BG;
		uint16_t fg = sel ? C_DARK : COLOR_DIM;
		ST7735S_FillRect(x + 2, 14, 13, 10, bg);
		UI_PrintString(num, x + 6, 15, fg, bg, 1);
	}

	/* Blue 7x6 board */
	ST7735S_FillRect(4, 26, 120, 88, C_BOARD);
	for (r = 0; r < ROWS; r++) {
		for (c = 0; c < COLS; c++) {
			uint8_t x = (uint8_t)(7 + c * 17);
			uint8_t y = (uint8_t)(28 + r * 14);
			uint16_t col = C_EMPTY;
			if (s_board[r][c] == 1) col = C_P1;
			else if (s_board[r][c] == 2) col = C_P2;
			draw_disc(x, y, col, s_win[r][c] != 0);
		}
	}

	/* Status line */
	ST7735S_FillRect(0, 116, 128, 12, COLOR_BG);
	if (s_winner == 1) {
		UI_PrintString(s_two_player ? "YELLOW WINS! * NEW" : "YOU WIN! * NEW", 10, 118, C_P1, COLOR_BG, 1);
	} else if (s_winner == 2) {
		UI_PrintString(s_two_player ? "RED WINS! * NEW" : "AI WINS! * NEW", 16, 118, C_P2, COLOR_BG, 1);
	} else if (s_winner == 3) {
		UI_PrintString("DRAW! * NEW GAME", 14, 118, COLOR_WARN, COLOR_BG, 1);
	} else if (s_cpu_wait) {
		UI_PrintString("AI THINKING...", 22, 118, C_P2, COLOR_BG, 1);
	} else if (s_turn == 1) {
		UI_PrintString("YEL: 1-7 OR MENU", 14, 118, C_P1, COLOR_BG, 1);
	} else {
		UI_PrintString("RED: 1-7 OR MENU", 14, 118, C_P2, COLOR_BG, 1);
	}
}

static void enter(void)
{
	s_two_player = false;
	s_score1 = 0;
	s_score2 = 0;
	reset_game();
}

static void leave(void)
{
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) return APPS_EXIT;

	if (k == KEY_HASH) {
		s_two_player = !s_two_player;
		s_score1 = 0;
		s_score2 = 0;
		RADIO_Beep(1100, 40);
		reset_game();
		return APPS_STAY;
	}

	if (k == KEY_STAR) {
		RADIO_Beep(1000, 40);
		reset_game();
		return APPS_STAY;
	}

	if (s_winner != 0) {
		if (k == KEY_ACT_MENU) reset_game();
		return APPS_STAY;
	}

	if (s_cpu_wait) return APPS_STAY;

	int d = KEY_Digit(k);
	if (d >= 1 && d <= 7) {
		drop_piece(d - 1);
		return APPS_STAY;
	}

	if (k == KEY_ACT_UP) {
		s_cursor = (s_cursor + 1) % COLS;
		s_redraw = true;
	} else if (k == KEY_ACT_DOWN) {
		s_cursor = (s_cursor + COLS - 1) % COLS;
		s_redraw = true;
	} else if (k == KEY_ACT_MENU) {
		drop_piece(s_cursor);
	}

	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (s_cpu_wait && gAppsUptimeMs >= s_cpu_at) {
		s_cpu_wait = false;
		int col = cpu_pick_col();
		if (col >= 0) drop_piece(col);
	}

	if (full) {
		s_full_draw = true;
		s_redraw = true;
	}

	if (s_redraw) {
		s_redraw = false;
		draw_screen();
	}
	return APPS_STAY;
}

USER_APP("DROP FOUR", enter, key, tick, leave,
         "1-7    DROP PIECE\n"
         "UP/DN  PICK COLUMN\n"
         "MENU   DROP / NEW\n"
         "*      NEW GAME\n"
         "#      AI / 2 PLAYERS\n"
         "EXIT   LEAVE");
