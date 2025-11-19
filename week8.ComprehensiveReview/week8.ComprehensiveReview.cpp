// Simple text-based Tic-Tac-Toe game with multithreading
// - Demonstrates classes & inheritance, control structures, file I/O, error handling
// - Adds multithreading: dedicated input thread + per-turn countdown timer
// - C++14-compatible and organized with clear comments and best-practice improvements

#include <iostream>
#include <vector>
#include <fstream>
#include <stdexcept>
#include <limits>
#include <ctime>
#include <iomanip> // for std::put_time
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <atomic>
#include <chrono>

// InputManager:
// - Runs a single background thread that reads moves from std::cin.
// - Pushes parsed moves into a thread-safe queue for the game to consume.
// This avoids spawning/canceling multiple blocking input threads.
class InputManager {
public:
    InputManager() : running_(false) {}
    ~InputManager() { stop(); }

    // Start the input thread
    void start() {
        running_.store(true);
        thread_ = std::thread(&InputManager::run, this);
    }

    // Stop the input thread and join it
    void stop() {
        running_.store(false);
        if (thread_.joinable()) {
            // Wake the thread if it is waiting on input; writing to std::cin is not possible here,
            // but setting running_ to false will end the loop after the blocking input completes.
            thread_.join();
        }
    }

    // Wait for a move up to timeout_seconds.
    // Returns true if a move was available and fills row/col, false on timeout.
    bool wait_for_move(int& row, int& col, int timeout_seconds) {
        std::unique_lock<std::mutex> lk(mtx_);
        if (queue_.empty()) {
            if (!cv_.wait_for(lk, std::chrono::seconds(timeout_seconds), [this]() { return !queue_.empty() || !running_.load(); })) {
                // timeout
                return false;
            }
        }
        if (!queue_.empty()) {
            auto p = queue_.front();
            queue_.pop();
            row = p.first;
            col = p.second;
            return true;
        }
        return false;
    }

private:
    // Background thread procedure: read pairs of ints from std::cin and push them into a queue.
    void run() {
        while (running_.load()) {
            int r, c;
            if (!(std::cin >> r >> c)) {
                // Handle invalid input or EOF:
                if (std::cin.eof()) {
                    // Stop on EOF
                    running_.store(false);
                    cv_.notify_all();
                    break;
                }
                // Non-integer input: clear and discard the rest of the line, then continue
                std::cin.clear();
                std::string discard;
                std::getline(std::cin, discard);
                std::cout << "Input error: please enter two integers (e.g. \"1 2\").\n";
                continue;
            }

            {
                std::lock_guard<std::mutex> lk(mtx_);
                queue_.push(std::make_pair(r, c));
            }
            cv_.notify_one();
        }
        // Ensure any waiters are woken up when exiting
        cv_.notify_all();
    }

    std::thread thread_;
    std::mutex mtx_;
    std::condition_variable cv_;
    std::queue<std::pair<int,int>> queue_;
    std::atomic<bool> running_;
};

class Game {
public:
    // Play runs the main game loop; derived classes implement specific games.
    virtual void play() = 0;
    virtual ~Game() = default;
};

class TicTacToe : public Game {
private:
    static constexpr std::size_t kBoardSize = 3; // board dimensions, change once if needed
    std::vector<std::vector<char>> board_;
    char currentPlayer_;
    bool gameRunning_;
    InputManager inputManager_; // dedicated input manager for threaded input

public:
    // Constructor: initialize an empty board and starting player
    TicTacToe()
        : board_(kBoardSize, std::vector<char>(kBoardSize, ' ')),
          currentPlayer_('X'),
          gameRunning_(true) {
        inputManager_.start();
    }

    ~TicTacToe() override {
        inputManager_.stop();
    }

    // Main game loop
    void play() override {
        while (gameRunning_) {
            printBoard();
            // Each move has a time limit (seconds).
            const int turnTimeLimitSeconds = 10;
            bool moved = playerMoveWithTimeout(turnTimeLimitSeconds);

            if (!moved) {
                std::cout << "Player " << currentPlayer_ << " ran out of time. Move skipped.\n";
                // Optionally, you could penalize the player or end the game here.
            }

            if (checkWin()) {
                printBoard();
                std::cout << "Player " << currentPlayer_ << " wins!\n";
                saveHighScore(currentPlayer_);
                gameRunning_ = false;
            } else if (isDraw()) {
                printBoard();
                std::cout << "It's a draw!\n";
                gameRunning_ = false;
            }

            // Only switch player if the game will continue
            if (gameRunning_) {
                switchPlayer();
            }
        }
    }

private:
    // Print the board to the console in a readable format
    void printBoard() const {
        std::cout << "  ";
        for (std::size_t col = 0; col < kBoardSize; ++col) {
            std::cout << col << (col + 1 < kBoardSize ? " " : "");
        }
        std::cout << '\n';

        for (std::size_t row = 0; row < kBoardSize; ++row) {
            std::cout << row << " ";
            for (std::size_t col = 0; col < kBoardSize; ++col) {
                std::cout << board_[row][col];
                if (col + 1 < kBoardSize) {
                    std::cout << "|";
                }
            }
            std::cout << '\n';

            if (row + 1 < kBoardSize) {
                // Divider line
                for (std::size_t i = 0; i < 2 * kBoardSize; ++i) std::cout << '-';
                std::cout << '\n';
            }
        }
    }

    // Prompt the current player for a move, but use the InputManager with a timeout.
    // Returns true if a valid move was made, false if timed out.
    bool playerMoveWithTimeout(int timeoutSeconds) {
        while (true) {
            std::cout << "Player " << currentPlayer_ << ", you have " << timeoutSeconds << " seconds to enter your move (row and column):\n";

            // Start a small thread to display the countdown concurrently.
            std::atomic<bool> stopCountdown(false);
            std::thread countdown([timeoutSeconds, &stopCountdown]() {
                for (int i = timeoutSeconds; i > 0; --i) {
                    if (stopCountdown.load()) return;
                    std::cout << "  Time remaining: " << i << "s\r" << std::flush;
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
                // Move to a new line after countdown completes
                if (!stopCountdown.load()) std::cout << "\n";
            });

            int row = -1, col = -1;
            bool gotMove = inputManager_.wait_for_move(row, col, timeoutSeconds);

            // Signal countdown to stop and join
            stopCountdown.store(true);
            if (countdown.joinable()) countdown.join();

            if (!gotMove) {
                // timed out
                return false;
            }

            // Validate the move
            if (row < 0 || col < 0 ||
                static_cast<std::size_t>(row) >= kBoardSize ||
                static_cast<std::size_t>(col) >= kBoardSize) {
                std::cout << "Invalid move: indices out of range (0..2). Try again.\n";
                // Restart the loop to allow another attempt (with full time again).
                continue;
            }

            if (board_[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] != ' ') {
                std::cout << "Invalid move: cell already occupied. Try again.\n";
                continue;
            }

            // Apply move
            board_[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] = currentPlayer_;
            return true;
        }
    }

    // Check whether the current player has won
    bool checkWin() const {
        // Rows & columns
        for (std::size_t i = 0; i < kBoardSize; ++i) {
            bool rowWin = true;
            bool colWin = true;
            for (std::size_t j = 0; j < kBoardSize; ++j) {
                if (board_[i][j] != currentPlayer_) rowWin = false;
                if (board_[j][i] != currentPlayer_) colWin = false;
            }
            if (rowWin || colWin) return true;
        }

        // Diagonals
        bool diag1 = true;
        bool diag2 = true;
        for (std::size_t i = 0; i < kBoardSize; ++i) {
            if (board_[i][i] != currentPlayer_) diag1 = false;
            if (board_[i][kBoardSize - 1 - i] != currentPlayer_) diag2 = false;
        }
        return diag1 || diag2;
    }

    // Check whether all cells are filled without a winner (draw)
    bool isDraw() const {
        for (const auto& row : board_) {
            for (char cell : row) {
                if (cell == ' ') return false;
            }
        }
        return true;
    }

    // Toggle the current player
    void switchPlayer() noexcept {
        currentPlayer_ = (currentPlayer_ == 'X') ? 'O' : 'X';
    }

    // Append a high-score entry to a file with a timestamp
    void saveHighScore(char winner) const {
        std::ofstream file("highscores.txt", std::ios::app);
        if (!file) {
            std::cerr << "Error: Unable to open highscores.txt for writing.\n";
            return;
        }

        // Timestamp for the entry
        std::time_t now = std::time(nullptr);
#ifdef _MSC_VER
        // MSVC's std::put_time works in C++11/14 as well
        std::tm tm_now;
        localtime_s(&tm_now, &now);
        file << std::put_time(&tm_now, "[%Y-%m-%d %H:%M:%S] ");
#else
        std::tm* tm_now = std::localtime(&now);
        if (tm_now) {
            file << std::put_time(tm_now, "[%Y-%m-%d %H:%M:%S] ");
        }
#endif

        file << "Player " << winner << " won the game.\n";
    }
};

int main() {
    // Top-level error handling to catch unexpected exceptions from the game
    try {
        std::cout << "Welcome to Tic-Tac-Toe!\n";
        TicTacToe game;
        game.play();
    } catch (const std::exception& e) {
        std::cerr << "An unexpected error occurred: " << e.what() << '\n';
        return EXIT_FAILURE;
    } catch (...) {
        std::cerr << "An unknown error occurred.\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}