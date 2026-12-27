#!/bin/bash
# Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file is part of vglog-filter and is licensed under
# the GNU General Public License v3.0 or later.
# See the LICENSE file in the project root for details.
#
# Comprehensive test runner for VGLOG-FILTER
# Runs both test-workflows and test/ folder tests
# Usage: ./run_tests.sh

# Don't use set -e to allow both test suites to run even if one fails

# Colors for output
RED='\033[1;31m'
GREEN='\033[1;32m'
BLUE='\033[0;34m'
YELLOW='\033[1;33m'
CYAN='\033[0;36m'
MAGENTA='\033[0;35m'
BOLD='\033[1m'
NC='\033[0m' # No Color

# Function to print colored output
# Note: These functions are defined for potential future use but not currently called
# print_status() {
#     echo -e "${BLUE}[INFO]${NC} $1"
# }

# print_success() {
#     echo -e "${GREEN}[SUCCESS]${NC} $1"
# }

print_error() {
    echo -e "${RED}[ERROR]${NC} $1"
}

print_header() {
    echo -e "${BOLD}${CYAN}============================================================${NC}"
    echo -e "${BOLD}${CYAN}       VGLOG-FILTER — Comprehensive Test Suite Results${NC}"
    echo -e "${BOLD}${CYAN}============================================================${NC}"
    echo ""
}

print_phase_header() {
    echo -e "${BOLD}${MAGENTA}PHASE $1: $2${NC}"
    echo -e "${MAGENTA}------------------------------------------------------------${NC}"
}

print_test_result() {
    local test_name="$1"
    local status="$2"
    local padding=""
    
    # Calculate padding to align test names
    local name_length=${#test_name}
    local max_length=40
    local padding_length=$((max_length - name_length))
    
    for ((i=0; i<padding_length; i++)); do
        padding+=" "
    done
    
    if [ "${status^^}" = "PASSED" ]; then
        echo -e "  ${GREEN}✔${NC} ${CYAN}$test_name${NC}${padding} ${GREEN}PASSED${NC}"
    elif [ "${status^^}" = "SKIPPED" ]; then
        echo -e "  ${YELLOW}–${NC} ${CYAN}$test_name${NC}${padding} ${YELLOW}SKIPPED${NC}"
    else
        echo -e "  ${RED}✖${NC} ${CYAN}$test_name${NC}${padding} ${RED}${status^^}${NC}"
    fi
}

print_summary() {
    local total="$1"
    local passed="$2"
    local failed="$3"
    local skipped="$4"
    local success_rate="$5"
    local status="$6"
    
    echo -e "${BOLD}${BLUE}--- $7 Summary ---${NC}"
    echo -e "${CYAN}Total tests :${NC} $total"
    
    # Only show passed count if not all tests failed
    if [ "$failed" -lt "$total" ]; then
        echo -e "${CYAN}Passed      :${NC} ${GREEN}$passed${NC}"
    fi
    
    # Only show failed count if not all tests passed
    if [ "$passed" -lt "$total" ]; then
        echo -e "${CYAN}Failed      :${NC} ${RED}$failed${NC}"
    fi
    
    # Only show skipped if there are any
    if [ "$skipped" -gt 0 ]; then
        echo -e "${CYAN}Skipped     :${NC} ${YELLOW}$skipped${NC}"
    fi
    
    echo -e "${CYAN}Success rate:${NC} ${BOLD}$success_rate%${NC}"
    echo -e "${CYAN}Status      :${NC} $status"
}

print_info_line() {
    local label="$1"
    local value="$2"
    echo -e "${CYAN}$label${NC} : ${YELLOW}$value${NC}"
}



print_separator() {
    echo -e "${MAGENTA}------------------------------------------------------------${NC}"
}

print_final_header() {
    echo -e "${BOLD}${BLUE}FINAL SUMMARY${NC}"
    echo -e "${BLUE}------------------------------------------------------------${NC}"
}

print_final_footer() {
    echo -e "${BOLD}${CYAN}============================================================${NC}"
}

CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" || exit 1
PROJECT_ROOT=$PWD
TEST_DIR="$PROJECT_ROOT/test"
BUILD_DIR="$PROJECT_ROOT/build-test"

# --- NEW: Test suite selection menu ---
AVAILABLE_SUITES=("ALL" "Workflow" "C++ Unit")
SUITE_DESCRIPTIONS=(
    "Run all test suites (C++ Unit + Workflow)"
    "Run only shell-based workflow tests"
    "Run only C++ unit tests"
)

print_suite_menu() {
    echo -e "${BOLD}${CYAN}Select a test suite to run:${NC}"
    for i in "${!AVAILABLE_SUITES[@]}"; do
        echo -e "  ${YELLOW}$i)${NC} ${BOLD}${AVAILABLE_SUITES[$i]}${NC} - ${SUITE_DESCRIPTIONS[$i]}"
    done
    echo -e ""
    echo -e "Press [Enter] or wait 5 seconds to select ${BOLD}${AVAILABLE_SUITES[0]}${NC} (default)"
}

# Check for TEST_SUITE environment variable override
if [[ -n "$TEST_SUITE" ]]; then
    # Use override value
    SUITE_CHOICE="$TEST_SUITE"
    echo -e "${BOLD}${CYAN}Using TEST_SUITE override: $TEST_SUITE${NC}"
else
    # Show menu and prompt
    print_suite_menu
    read -r -t 5 -p "Enter your choice [0-$(( ${#AVAILABLE_SUITES[@]} - 1 ))]: " SUITE_CHOICE
    if [[ -z "$SUITE_CHOICE" ]]; then
        SUITE_CHOICE=0
    fi
fi

# Validate selection (for both override and interactive)
if ! [[ "$SUITE_CHOICE" =~ ^[0-9]+$ ]] || (( SUITE_CHOICE < 0 || SUITE_CHOICE >= ${#AVAILABLE_SUITES[@]} )); then
    echo -e "${RED}Invalid selection. Defaulting to ${AVAILABLE_SUITES[0]}.${NC}"
    SUITE_CHOICE=0
fi
SELECTED_SUITE="${AVAILABLE_SUITES[$SUITE_CHOICE]}"
echo -e "\n${BOLD}Selected suite:${NC} ${CYAN}$SELECTED_SUITE${NC}\n"

mkdir -p test_results || exit 1

# Track overall test results
OVERALL_RESULT=0
WORKFLOW_RESULT=0
CPP_RESULT=0
FAILED_SUITES=()

# Initialize workflow test counters
WORKFLOW_TOTAL=0
WORKFLOW_PASSED=0
WORKFLOW_FAILED=0
WORKFLOW_SKIPPED=0

# Initialize C++ test counters
CPP_TOTAL=0
CPP_PASSED=0
CPP_FAILED=0
CPP_SUCCESS_RATE=0

print_header

# PHASE 1: C++ Unit Tests
if [[ "$SELECTED_SUITE" == "ALL" || "$SELECTED_SUITE" == "C++ Unit" ]]; then
    if [[ "$SELECTED_SUITE" == "ALL" ]]; then
        print_phase_header "1" "C++ Unit Tests"
    else
        echo -e "${BOLD}${MAGENTA}C++ Unit Tests${NC}"
        echo -e "${MAGENTA}------------------------------------------------------------${NC}"
    fi
    print_info_line "Project root" "$PROJECT_ROOT"
    print_info_line "Test directory" "$TEST_DIR"
    print_info_line "Build directory" "$BUILD_DIR"
    echo ""

    # Run C++ tests
    if [ -f "./test/run_unit_tests.sh" ]; then
        # Capture the output and exit code
        ./test/run_unit_tests.sh
        CPP_RESULT=$?
        
        CTEST_LOG="test_results/ctest_detailed.log"
        CTEST_SUMMARY=""
        if [ -f "$CTEST_LOG" ]; then
            CTEST_SUMMARY=$(sed -nE \
                -e 's/^([0-9]+)% tests passed, ([0-9]+) tests? failed out of ([0-9]+)[[:space:]]*$/\1 \2 \3/p' \
                -e 's/^100% tests passed out of ([0-9]+)[[:space:]]*$/100 0 \1/p' \
                "$CTEST_LOG" | tail -n 1)
        fi
        if [ -n "$CTEST_SUMMARY" ]; then
            read -r CPP_SUCCESS_RATE CPP_FAILED CPP_TOTAL <<< "$CTEST_SUMMARY"
            CPP_PASSED=$((CPP_TOTAL - CPP_FAILED))
        fi
        
        # Determine C++ status
        if [ "$CPP_RESULT" -eq 0 ] && [ -n "$CTEST_SUMMARY" ] && [ "$CPP_FAILED" -eq 0 ]; then
            CPP_STATUS="${GREEN}✅ PASSED${NC}"
        else
            CPP_STATUS="${RED}❌ FAILED${NC}"
            OVERALL_RESULT=1
            FAILED_SUITES+=("C++ Unit")
        fi
        
        if [ -f "$CTEST_LOG" ]; then
            echo -e "${BOLD}${YELLOW}Individual Test Executables:${NC}"
            while IFS= read -r line; do
                if [[ $line =~ ^[[:space:]]*[0-9]+/[0-9]+[[:space:]]+Test[[:space:]]+\#[0-9]+:[[:space:]]+(.+[^[:space:]]|[^[:space:]])[[:space:]]+\.+(.*)$ ]]; then
                    test_name="${BASH_REMATCH[1]}"
                    if [[ ${BASH_REMATCH[2]} =~ ^[[:space:]]*Passed([[:space:]]|$) ]]; then
                        print_test_result "$test_name" "PASSED"
                    else
                        print_test_result "$test_name" "FAILED"
                    fi
                fi
            done < "$CTEST_LOG"
            echo ""
        fi
        
        print_summary "$CPP_TOTAL" "$CPP_PASSED" "$CPP_FAILED" "0" "$CPP_SUCCESS_RATE" "$CPP_STATUS" "C++ Unit Test"
        
    else
        print_error "test/run_unit_tests.sh not found"
        CPP_STATUS="${RED}❌ FAILED (script not found)${NC}"
        OVERALL_RESULT=1
        FAILED_SUITES+=("C++ Unit")
    fi
    if [[ "$SELECTED_SUITE" == "ALL" ]]; then
        echo ""
        print_separator
        echo ""
    fi
fi

# PHASE 2: Shell-based Workflow Tests
if [[ "$SELECTED_SUITE" == "ALL" || "$SELECTED_SUITE" == "Workflow" ]]; then
    if [[ "$SELECTED_SUITE" == "ALL" ]]; then
        print_phase_header "2" "Shell-based Workflow Tests"
    else
        echo -e "${BOLD}${MAGENTA}Shell-based Workflow Tests${NC}"
        echo -e "${MAGENTA}------------------------------------------------------------${NC}"
    fi
    print_info_line "Output directory" "test_results"
    print_info_line "Summary file" "test_results/summary.txt"
    print_info_line "Detailed log" "test_results/detailed.log"
    print_info_line "Start time" "$(date)"
    echo ""

    if [ -f "./test-workflows/run_workflow_tests.sh" ]; then
        rm -f -- test_results/summary.txt test_results/detailed.log || exit 1
        ./test-workflows/run_workflow_tests.sh
        WORKFLOW_RESULT=$?

        WORKFLOW_COUNTS=""
        if [[ -s test_results/summary.txt ]]; then
            WORKFLOW_COUNTS=$(awk '
                $1 == "Total" && $2 == "tests:" && $3 ~ /^[0-9]+$/ { total = $3 }
                $1 == "Passed:" && $2 ~ /^[0-9]+$/ { passed = $2 }
                $1 == "Failed:" && $2 ~ /^[0-9]+$/ { failed = $2 }
                $1 == "Skipped:" && $2 ~ /^[0-9]+$/ { skipped = $2 }
                END {
                    if (total != "" && failed != "")
                        print total + 0, passed + 0, failed + 0, skipped + 0
                }
            ' test_results/summary.txt)
        fi
        if [[ -n "$WORKFLOW_COUNTS" ]]; then
            read -r WORKFLOW_TOTAL WORKFLOW_PASSED WORKFLOW_FAILED WORKFLOW_SKIPPED <<< "$WORKFLOW_COUNTS"
        fi

        WORKFLOW_SUCCESS_RATE=0
        if [ "$WORKFLOW_TOTAL" -gt 0 ]; then
            WORKFLOW_SUCCESS_RATE=$((WORKFLOW_PASSED * 100 / WORKFLOW_TOTAL))
        fi

        WORKFLOW_ERROR=""
        if [ "$WORKFLOW_RESULT" -ne 0 ]; then
            WORKFLOW_ERROR="runner exited with status $WORKFLOW_RESULT"
        elif [[ -z "$WORKFLOW_COUNTS" ]]; then
            WORKFLOW_ERROR="summary missing or incomplete"
        elif [ "$WORKFLOW_TOTAL" -eq 0 ]; then
            WORKFLOW_ERROR="summary reports zero tests"
        elif [ "$WORKFLOW_FAILED" -ne 0 ]; then
            WORKFLOW_ERROR="some tests failed"
        fi

        if [[ -n "$WORKFLOW_ERROR" ]]; then
            WORKFLOW_STATUS="${RED}❌ FAILED ($WORKFLOW_ERROR)${NC}"
            OVERALL_RESULT=1
            FAILED_SUITES+=("Workflow")
        else
            WORKFLOW_STATUS="${GREEN}✅ PASSED${NC}"
        fi

        if [ -f "test_results/detailed.log" ]; then
            while IFS= read -r line || [[ -n "$line" ]]; do
                if [[ $line =~ ^\[[^]]+\]\ (.+):\ (PASSED|FAILED|SKIPPED|TIMEOUT)([[:space:]]|$) ]]; then
                    print_test_result "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}"
                fi
            done < "test_results/detailed.log"
            echo ""
        else
            echo "Detailed workflow log is missing (test_results/detailed.log)."
        fi

        print_summary "$WORKFLOW_TOTAL" "$WORKFLOW_PASSED" "$WORKFLOW_FAILED" "$WORKFLOW_SKIPPED" "$WORKFLOW_SUCCESS_RATE" "$WORKFLOW_STATUS" "Workflow Test"
    else
        print_error "test-workflows/run_workflow_tests.sh not found"
        WORKFLOW_STATUS="${RED}❌ FAILED (script not found)${NC}"
        OVERALL_RESULT=1
        FAILED_SUITES+=("Workflow")
    fi
fi

# FINAL SUMMARY
print_final_header

# Determine final status
if [ $OVERALL_RESULT -eq 0 ]; then
    FINAL_STATUS="${GREEN}✅ All test suites passed${NC}"
else
    if [ ${#FAILED_SUITES[@]} -eq 1 ]; then
        FINAL_STATUS="${RED}❌ ${FAILED_SUITES[0]} test suite failed${NC}"
    else
        FINAL_STATUS="${RED}❌ Failed test suites:${NC}"
        for suite in "${FAILED_SUITES[@]}"; do
            echo -e "  ${RED}• $suite${NC}"
        done
    fi
fi

echo -e "${CYAN}Workflow tests :${NC} $WORKFLOW_STATUS  ${CYAN}($WORKFLOW_PASSED/$WORKFLOW_TOTAL passed)${NC}"
echo -e "${CYAN}C++ unit tests :${NC} $CPP_STATUS  ${CYAN}($CPP_PASSED/$CPP_TOTAL passed)${NC}"
echo ""
echo -e "${CYAN}Overall result :${NC} $FINAL_STATUS"

# Generate comprehensive test summary
COMPREHENSIVE_SUMMARY="$PROJECT_ROOT/test_results/comprehensive_test_summary.txt"

# Calculate totals
TOTAL_TESTS=$((WORKFLOW_TOTAL + CPP_TOTAL))
TOTAL_PASSED=$((WORKFLOW_PASSED + CPP_PASSED))
TOTAL_FAILED=$((WORKFLOW_FAILED + CPP_FAILED))
TOTAL_SKIPPED=$WORKFLOW_SKIPPED

# Calculate overall success rate
OVERALL_SUCCESS_RATE=0
if [[ "$SELECTED_SUITE" == "C++ Unit" ]]; then
    OVERALL_SUCCESS_RATE=$CPP_SUCCESS_RATE
elif [ "$TOTAL_TESTS" -gt 0 ]; then
    OVERALL_SUCCESS_RATE=$((TOTAL_PASSED * 100 / TOTAL_TESTS))
fi

# Generate comprehensive summary
if {
    echo "=========================================="
    echo "      VGLOG-FILTER COMPREHENSIVE TEST SUMMARY"
    echo "=========================================="
    echo "Generated: $(date)"
    echo ""
    echo "OVERALL RESULTS:"
    echo "Total tests: $TOTAL_TESTS"
    echo "Passed: $TOTAL_PASSED"
    echo "Failed: $TOTAL_FAILED"
    echo "Skipped: $TOTAL_SKIPPED"
    echo "Overall success rate: $OVERALL_SUCCESS_RATE%"
    echo ""
    echo "BREAKDOWN BY TEST TYPE:"
    echo ""
    echo "Workflow Tests:"
    echo "  Total: $WORKFLOW_TOTAL"
    echo "  Passed: $WORKFLOW_PASSED"
    echo "  Failed: $WORKFLOW_FAILED"
    echo "  Skipped: $WORKFLOW_SKIPPED"
    if [ "$WORKFLOW_TOTAL" -gt 0 ]; then
        WORKFLOW_RATE=$((WORKFLOW_PASSED * 100 / WORKFLOW_TOTAL))
        echo "  Success rate: $WORKFLOW_RATE%"
    fi
    echo ""
    echo "C++ Unit Tests:"
    echo "  Total: $CPP_TOTAL"
    echo "  Passed: $CPP_PASSED"
    echo "  Failed: $CPP_FAILED"
    echo "  Skipped: 0"
    if [ "$CPP_TOTAL" -gt 0 ]; then
        echo "  Success rate: $CPP_SUCCESS_RATE%"
    fi
    echo ""
    echo "DETAILED LOGS:"
    echo "Workflow test summary: test_results/summary.txt"
    echo "C++ unit test summary: test_results/cpp_unit_test_summary.txt"
    echo "Workflow detailed log: test_results/detailed.log"
    echo "C++ detailed log: test_results/ctest_detailed.log"
    echo "C++ build log: test_results/build.log"
    echo "Individual test outputs: test_results/"
    echo ""
    echo "=========================================="
} > "$COMPREHENSIVE_SUMMARY"; then
    echo -e "${CYAN}Comprehensive summary saved to:${NC}"
    echo -e "  ${YELLOW}$COMPREHENSIVE_SUMMARY${NC}"
else
    print_error "Could not write comprehensive summary to $COMPREHENSIVE_SUMMARY"
    OVERALL_RESULT=1
fi

print_final_footer

exit $OVERALL_RESULT
