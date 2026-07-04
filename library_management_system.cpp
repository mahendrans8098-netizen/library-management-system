/*
    Library Management System (C++)
    ================================
    An object-oriented console application for managing books, members,
    and borrowing records in a library.

    Features:
        - Add / list books
        - Add / list members
        - Issue books to members
        - Return books
        - Search books by title or author
        - Persistent storage using a simple text file (data survives between runs)

    Compile:
        g++ -std=c++17 -O2 -o library library_management_system.cpp
    Run:
        ./library
*/

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <ctime>
#include <iomanip>

const std::string DATA_FILE = "library_data.txt";
const int LOAN_PERIOD_DAYS = 14;

// ---------------------------------------------------------------------------
// Utility helpers
// ---------------------------------------------------------------------------

std::string toLower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                    [](unsigned char c) { return std::tolower(c); });
    return out;
}

std::string todayString() {
    std::time_t t = std::time(nullptr);
    std::tm* now = std::localtime(&t);
    std::ostringstream oss;
    oss << std::put_time(now, "%Y-%m-%d");
    return oss.str();
}

std::string addDaysToToday(int days) {
    std::time_t t = std::time(nullptr);
    t += days * 24 * 60 * 60;
    std::tm* future = std::localtime(&t);
    std::ostringstream oss;
    oss << std::put_time(future, "%Y-%m-%d");
    return oss.str();
}

// Escape/unescape helpers so our simple pipe-delimited file format
// survives fields that might (rarely) contain a pipe character.
std::string escapeField(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '|') out += "\\p";
        else if (c == ',') out += "\\c";
        else out += c;
    }
    return out;
}

std::string unescapeField(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            if (s[i + 1] == 'p') { out += '|'; ++i; continue; }
            if (s[i + 1] == 'c') { out += ','; ++i; continue; }
        }
        out += s[i];
    }
    return out;
}

std::vector<std::string> splitPipe(const std::string& line) {
    std::vector<std::string> fields;
    std::stringstream ss(line);
    std::string field;
    while (std::getline(ss, field, '|')) {
        fields.push_back(unescapeField(field));
    }
    return fields;
}

// ---------------------------------------------------------------------------
// Domain classes
// ---------------------------------------------------------------------------

class Book {
public:
    std::string isbn;
    std::string title;
    std::string author;
    int totalCopies;
    int availableCopies;

    Book() : totalCopies(0), availableCopies(0) {}
    Book(std::string isbn_, std::string title_, std::string author_, int total, int available)
        : isbn(std::move(isbn_)), title(std::move(title_)), author(std::move(author_)),
          totalCopies(total), availableCopies(available) {}

    std::string toLine() const {
        std::ostringstream oss;
        oss << "BOOK|" << escapeField(isbn) << "|" << escapeField(title) << "|"
            << escapeField(author) << "|" << totalCopies << "|" << availableCopies;
        return oss.str();
    }

    std::string display() const {
        std::ostringstream oss;
        oss << "[" << isbn << "] '" << title << "' by " << author
            << " (" << availableCopies << "/" << totalCopies << " available)";
        return oss.str();
    }
};

class Member {
public:
    std::string memberId;
    std::string name;
    std::string email;
    std::vector<std::string> borrowedIsbns;

    Member() {}
    Member(std::string id, std::string name_, std::string email_)
        : memberId(std::move(id)), name(std::move(name_)), email(std::move(email_)) {}

    std::string toLine() const {
        std::ostringstream oss;
        oss << "MEMBER|" << escapeField(memberId) << "|" << escapeField(name) << "|"
            << escapeField(email) << "|";
        for (size_t i = 0; i < borrowedIsbns.size(); ++i) {
            if (i) oss << ",";
            oss << escapeField(borrowedIsbns[i]);
        }
        return oss.str();
    }

    std::string display() const {
        std::ostringstream oss;
        oss << "[" << memberId << "] " << name << " <" << email << "> | Borrowed: ";
        if (borrowedIsbns.empty()) {
            oss << "None";
        } else {
            for (size_t i = 0; i < borrowedIsbns.size(); ++i) {
                if (i) oss << ", ";
                oss << borrowedIsbns[i];
            }
        }
        return oss.str();
    }
};

class BorrowRecord {
public:
    std::string isbn;
    std::string memberId;
    std::string issueDate;
    std::string dueDate;
    std::string returnDate; // empty string means still on loan

    BorrowRecord() {}
    BorrowRecord(std::string isbn_, std::string memberId_, std::string issue,
                 std::string due, std::string ret = "")
        : isbn(std::move(isbn_)), memberId(std::move(memberId_)),
          issueDate(std::move(issue)), dueDate(std::move(due)), returnDate(std::move(ret)) {}

    std::string toLine() const {
        std::ostringstream oss;
        oss << "RECORD|" << escapeField(isbn) << "|" << escapeField(memberId) << "|"
            << escapeField(issueDate) << "|" << escapeField(dueDate) << "|"
            << escapeField(returnDate);
        return oss.str();
    }

    std::string display() const {
        std::ostringstream oss;
        oss << "ISBN " << isbn << " -> Member " << memberId
            << " | Issued " << issueDate << " | ";
        if (returnDate.empty()) oss << "Due " << dueDate;
        else oss << "Returned on " << returnDate;
        return oss.str();
    }
};

// ---------------------------------------------------------------------------
// Library: central manager class
// ---------------------------------------------------------------------------

class Library {
private:
    std::vector<Book> books;
    std::vector<Member> members;
    std::vector<BorrowRecord> records;
    int nextMemberId = 1;
    std::string dataFile;

    Book* findBookByIsbn(const std::string& isbn) {
        for (auto& b : books) if (b.isbn == isbn) return &b;
        return nullptr;
    }

    Member* findMemberById(const std::string& id) {
        for (auto& m : members) if (m.memberId == id) return &m;
        return nullptr;
    }

public:
    explicit Library(std::string file = DATA_FILE) : dataFile(std::move(file)) {
        load();
    }

    // ---------- Persistence ----------

    void load() {
        std::ifstream in(dataFile);
        if (!in.is_open()) return;

        std::string line;
        while (std::getline(in, line)) {
            if (line.empty()) continue;
            auto fields = splitPipe(line);
            if (fields.empty()) continue;

            if (fields[0] == "BOOK" && fields.size() >= 6) {
                books.emplace_back(fields[1], fields[2], fields[3],
                                    std::stoi(fields[4]), std::stoi(fields[5]));
            } else if (fields[0] == "MEMBER" && fields.size() >= 4) {
                Member m(fields[1], fields[2], fields[3]);
                if (fields.size() >= 5 && !fields[4].empty()) {
                    std::stringstream ss(fields[4]);
                    std::string isbn;
                    while (std::getline(ss, isbn, ',')) {
                        m.borrowedIsbns.push_back(isbn);
                    }
                }
                members.push_back(m);
                int idNum = 0;
                try { idNum = std::stoi(fields[1].substr(1)); } catch (...) {}
                if (idNum >= nextMemberId) nextMemberId = idNum + 1;
            } else if (fields[0] == "RECORD" && fields.size() >= 6) {
                records.emplace_back(fields[1], fields[2], fields[3], fields[4], fields[5]);
            }
        }
    }

    void save() {
        std::ofstream out(dataFile, std::ios::trunc);
        for (auto& b : books) out << b.toLine() << "\n";
        for (auto& m : members) out << m.toLine() << "\n";
        for (auto& r : records) out << r.toLine() << "\n";
    }

    // ---------- Book Management ----------

    void addBook(const std::string& isbn, const std::string& title,
                 const std::string& author, int copies) {
        Book* existing = findBookByIsbn(isbn);
        if (existing) {
            existing->totalCopies += copies;
            existing->availableCopies += copies;
            std::cout << "Added " << copies << " more copies of existing book: "
                      << existing->display() << "\n";
        } else {
            Book b(isbn, title, author, copies, copies);
            books.push_back(b);
            std::cout << "Book added: " << b.display() << "\n";
        }
        save();
    }

    void listBooks() {
        if (books.empty()) {
            std::cout << "No books in the library yet.\n";
            return;
        }
        std::vector<Book> sorted = books;
        std::sort(sorted.begin(), sorted.end(), [](const Book& a, const Book& b) {
            return toLower(a.title) < toLower(b.title);
        });
        for (auto& b : sorted) std::cout << "  " << b.display() << "\n";
    }

    // ---------- Member Management ----------

    void addMember(const std::string& name, const std::string& email) {
        std::ostringstream idStream;
        idStream << "M" << std::setw(4) << std::setfill('0') << nextMemberId;
        std::string id = idStream.str();
        nextMemberId++;

        Member m(id, name, email);
        members.push_back(m);
        std::cout << "Member registered: " << m.display() << "\n";
        save();
    }

    void listMembers() {
        if (members.empty()) {
            std::cout << "No members registered yet.\n";
            return;
        }
        for (auto& m : members) std::cout << "  " << m.display() << "\n";
    }

    // ---------- Issue / Return ----------

    bool issueBook(const std::string& isbn, const std::string& memberId) {
        Book* book = findBookByIsbn(isbn);
        Member* member = findMemberById(memberId);

        if (!book) {
            std::cout << "Error: No book found with ISBN '" << isbn << "'.\n";
            return false;
        }
        if (!member) {
            std::cout << "Error: No member found with ID '" << memberId << "'.\n";
            return false;
        }
        if (book->availableCopies <= 0) {
            std::cout << "Error: '" << book->title << "' has no available copies right now.\n";
            return false;
        }
        if (std::find(member->borrowedIsbns.begin(), member->borrowedIsbns.end(), isbn)
            != member->borrowedIsbns.end()) {
            std::cout << "Error: " << member->name << " has already borrowed '"
                      << book->title << "'.\n";
            return false;
        }

        std::string issueDate = todayString();
        std::string dueDate = addDaysToToday(LOAN_PERIOD_DAYS);

        book->availableCopies--;
        member->borrowedIsbns.push_back(isbn);
        records.emplace_back(isbn, memberId, issueDate, dueDate);

        std::cout << "'" << book->title << "' issued to " << member->name
                   << ". Due back by " << dueDate << ".\n";
        save();
        return true;
    }

    bool returnBook(const std::string& isbn, const std::string& memberId) {
        Book* book = findBookByIsbn(isbn);
        Member* member = findMemberById(memberId);

        if (!book || !member) {
            std::cout << "Error: Invalid book ISBN or member ID.\n";
            return false;
        }

        auto it = std::find(member->borrowedIsbns.begin(), member->borrowedIsbns.end(), isbn);
        if (it == member->borrowedIsbns.end()) {
            std::cout << "Error: " << member->name << " does not currently have this book on loan.\n";
            return false;
        }

        member->borrowedIsbns.erase(it);
        book->availableCopies++;

        for (auto rit = records.rbegin(); rit != records.rend(); ++rit) {
            if (rit->isbn == isbn && rit->memberId == memberId && rit->returnDate.empty()) {
                rit->returnDate = todayString();
                break;
            }
        }

        std::cout << "'" << book->title << "' returned by " << member->name << ". Thank you!\n";
        save();
        return true;
    }

    // ---------- Search ----------

    std::vector<Book> searchByTitle(const std::string& keyword) {
        std::string kw = toLower(keyword);
        std::vector<Book> results;
        for (auto& b : books) {
            if (toLower(b.title).find(kw) != std::string::npos) results.push_back(b);
        }
        return results;
    }

    std::vector<Book> searchByAuthor(const std::string& keyword) {
        std::string kw = toLower(keyword);
        std::vector<Book> results;
        for (auto& b : books) {
            if (toLower(b.author).find(kw) != std::string::npos) results.push_back(b);
        }
        return results;
    }

    std::vector<Book> search(const std::string& keyword) {
        std::vector<Book> combined = searchByTitle(keyword);
        std::vector<Book> byAuthor = searchByAuthor(keyword);
        for (auto& b : byAuthor) {
            bool exists = std::any_of(combined.begin(), combined.end(),
                                       [&](const Book& x) { return x.isbn == b.isbn; });
            if (!exists) combined.push_back(b);
        }
        return combined;
    }

    // ---------- Reports ----------

    void listBorrowed() {
        bool any = false;
        for (auto& r : records) {
            if (r.returnDate.empty()) {
                std::cout << "  " << r.display() << "\n";
                any = true;
            }
        }
        if (!any) std::cout << "No books are currently on loan.\n";
    }
};

// ---------------------------------------------------------------------------
// Console Interface
// ---------------------------------------------------------------------------

void printMenu() {
    std::cout << "\n========== Library Management System ==========\n"
               << "1.  Add Book\n"
               << "2.  List Books\n"
               << "3.  Register Member\n"
               << "4.  List Members\n"
               << "5.  Issue Book\n"
               << "6.  Return Book\n"
               << "7.  Search Books (title or author)\n"
               << "8.  View Currently Borrowed Books\n"
               << "0.  Exit\n"
               << "=================================================\n";
}

std::string prompt(const std::string& text) {
    std::cout << text;
    std::string line;
    std::getline(std::cin, line);
    return line;
}

int main() {
    Library library;

    while (true) {
        printMenu();
        std::string choice = prompt("Enter your choice: ");

        if (choice == "1") {
            std::string isbn = prompt("ISBN: ");
            std::string title = prompt("Title: ");
            std::string author = prompt("Author: ");
            std::string copiesStr = prompt("Number of copies [1]: ");
            int copies = 1;
            if (!copiesStr.empty()) {
                try { copies = std::stoi(copiesStr); }
                catch (...) { std::cout << "Invalid number, defaulting to 1 copy.\n"; copies = 1; }
            }
            library.addBook(isbn, title, author, copies);

        } else if (choice == "2") {
            std::cout << "\n--- Book Catalog ---\n";
            library.listBooks();

        } else if (choice == "3") {
            std::string name = prompt("Member name: ");
            std::string email = prompt("Member email: ");
            library.addMember(name, email);

        } else if (choice == "4") {
            std::cout << "\n--- Registered Members ---\n";
            library.listMembers();

        } else if (choice == "5") {
            std::string isbn = prompt("Book ISBN: ");
            std::string memberId = prompt("Member ID: ");
            library.issueBook(isbn, memberId);

        } else if (choice == "6") {
            std::string isbn = prompt("Book ISBN: ");
            std::string memberId = prompt("Member ID: ");
            library.returnBook(isbn, memberId);

        } else if (choice == "7") {
            std::string keyword = prompt("Enter title or author keyword: ");
            auto results = library.search(keyword);
            if (!results.empty()) {
                std::cout << "\nFound " << results.size() << " result(s):\n";
                for (auto& b : results) std::cout << "  " << b.display() << "\n";
            } else {
                std::cout << "No matching books found.\n";
            }

        } else if (choice == "8") {
            std::cout << "\n--- Currently Borrowed Books ---\n";
            library.listBorrowed();

        } else if (choice == "0") {
            std::cout << "Goodbye!\n";
            break;

        } else {
            std::cout << "Invalid choice, please try again.\n";
        }
    }

    return 0;
}
