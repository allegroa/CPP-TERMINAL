#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <optional>
#include <stdexcept>

namespace cpp_terminal::market {

// Media Mobile Semplice (SMA) incrementale deterministica
class SmaIndicator {
public:
    explicit SmaIndicator(std::size_t period)
        : period_(period) {
        if (period_ == 0u) {
            throw std::invalid_argument("SmaIndicator richiede period > 0");
        }
    }

    std::optional<double> update(double value) {
        window_.push_back(value);
        sum_ += value;
        if (window_.size() > period_) {
            sum_ -= window_.front();
            window_.pop_front();
        }
        if (window_.size() < period_) {
            return std::nullopt;
        }
        current_ = sum_ / static_cast<double>(period_);
        return current_;
    }

    [[nodiscard]] std::optional<double> value() const noexcept { return current_; }
    [[nodiscard]] std::size_t period() const noexcept { return period_; }

    void reset() {
        window_.clear();
        sum_ = 0.0;
        current_.reset();
    }

private:
    std::size_t period_;
    std::deque<double> window_;
    double sum_ = 0.0;
    std::optional<double> current_;
};

// Media Mobile Esponenziale (EMA) inizializzata con SMA sui primi N campioni
class EmaIndicator {
public:
    explicit EmaIndicator(std::size_t period)
        : period_(period),
          alpha_(2.0 / static_cast<double>(period + 1u)) {
        if (period_ == 0u) {
            throw std::invalid_argument("EmaIndicator richiede period > 0");
        }
    }

    std::optional<double> update(double value) {
        if (!current_.has_value()) {
            seed_sum_ += value;
            ++seed_count_;
            if (seed_count_ < period_) {
                return std::nullopt;
            }
            current_ = seed_sum_ / static_cast<double>(period_);
            return current_;
        }
        current_ = alpha_ * value + (1.0 - alpha_) * (*current_);
        return current_;
    }

    [[nodiscard]] std::optional<double> value() const noexcept { return current_; }
    [[nodiscard]] std::size_t period() const noexcept { return period_; }

    void reset() {
        seed_sum_ = 0.0;
        seed_count_ = 0u;
        current_.reset();
    }

private:
    std::size_t period_;
    double alpha_;
    double seed_sum_ = 0.0;
    std::size_t seed_count_ = 0u;
    std::optional<double> current_;
};

struct BollingerValue {
    double middle = 0.0;
    double upper = 0.0;
    double lower = 0.0;
    double bandwidth = 0.0;
    double percent_b = 0.0;
};

// Bande di Bollinger con varianza esatta a due passaggi sulla finestra corrente
class BollingerBandsIndicator {
public:
    explicit BollingerBandsIndicator(std::size_t period, double std_dev_mult = 2.0)
        : period_(period),
          mult_(std_dev_mult) {
        if (period_ == 0u) {
            throw std::invalid_argument("BollingerBandsIndicator richiede period > 0");
        }
    }

    std::optional<BollingerValue> update(double value) {
        window_.push_back(value);
        if (window_.size() > period_) {
            window_.pop_front();
        }
        if (window_.size() < period_) {
            return std::nullopt;
        }

        double sum = 0.0;
        for (double v : window_) {
            sum += v;
        }
        const double mean = sum / static_cast<double>(period_);

        double sq_sum = 0.0;
        for (double v : window_) {
            const double d = v - mean;
            sq_sum += d * d;
        }
        const double stddev = std::sqrt(sq_sum / static_cast<double>(period_));

        BollingerValue res;
        res.middle = mean;
        res.upper = mean + mult_ * stddev;
        res.lower = mean - mult_ * stddev;
        const double width = res.upper - res.lower;
        res.bandwidth = (std::abs(mean) > 1e-12) ? (width / mean) : 0.0;
        res.percent_b = (width > 1e-12) ? ((value - res.lower) / width) : 0.5;
        current_ = res;
        return current_;
    }

    [[nodiscard]] std::optional<BollingerValue> value() const noexcept { return current_; }

    void reset() {
        window_.clear();
        current_.reset();
    }

private:
    std::size_t period_;
    double mult_;
    std::deque<double> window_;
    std::optional<BollingerValue> current_;
};

// Relative Strength Index (RSI) con Wilder smoothing
class RsiIndicator {
public:
    explicit RsiIndicator(std::size_t period = 14u)
        : period_(period) {
        if (period_ == 0u) {
            throw std::invalid_argument("RsiIndicator richiede period > 0");
        }
    }

    std::optional<double> update(double close) {
        if (!prev_close_.has_value()) {
            prev_close_ = close;
            return std::nullopt;
        }

        const double diff = close - *prev_close_;
        prev_close_ = close;
        const double gain = (diff > 0.0) ? diff : 0.0;
        const double loss = (diff < 0.0) ? -diff : 0.0;

        if (!initialized_) {
            seed_gain_ += gain;
            seed_loss_ += loss;
            ++seed_deltas_;
            if (seed_deltas_ < period_) {
                return std::nullopt;
            }
            const double denom = static_cast<double>(period_);
            avg_gain_ = seed_gain_ / denom;
            avg_loss_ = seed_loss_ / denom;
            initialized_ = true;
        } else {
            const double p = static_cast<double>(period_);
            avg_gain_ = ((avg_gain_ * (p - 1.0)) + gain) / p;
            avg_loss_ = ((avg_loss_ * (p - 1.0)) + loss) / p;
        }

        current_ = compute_rsi(avg_gain_, avg_loss_);
        return current_;
    }

    [[nodiscard]] std::optional<double> value() const noexcept { return current_; }

    void reset() {
        prev_close_.reset();
        seed_gain_ = 0.0;
        seed_loss_ = 0.0;
        seed_deltas_ = 0u;
        initialized_ = false;
        avg_gain_ = 0.0;
        avg_loss_ = 0.0;
        current_.reset();
    }

private:
    [[nodiscard]] static double compute_rsi(double ag, double al) noexcept {
        if (al <= 1e-15 && ag <= 1e-15) {
            return 50.0;
        }
        if (al <= 1e-15) {
            return 100.0;
        }
        const double rs = ag / al;
        return 100.0 - (100.0 / (1.0 + rs));
    }

    std::size_t period_;
    std::optional<double> prev_close_;
    double seed_gain_ = 0.0;
    double seed_loss_ = 0.0;
    std::size_t seed_deltas_ = 0u;
    bool initialized_ = false;
    double avg_gain_ = 0.0;
    double avg_loss_ = 0.0;
    std::optional<double> current_;
};

// Average True Range (ATR) di Wilder
class AtrIndicator {
public:
    explicit AtrIndicator(std::size_t period = 14u)
        : period_(period) {
        if (period_ == 0u) {
            throw std::invalid_argument("AtrIndicator richiede period > 0");
        }
    }

    std::optional<double> update(double high, double low, double close) {
        double tr = std::max(0.0, high - low);
        if (prev_close_.has_value()) {
            const double pc = *prev_close_;
            tr = std::max({tr, std::abs(high - pc), std::abs(low - pc)});
        }
        prev_close_ = close;

        if (!current_.has_value()) {
            seed_tr_ += tr;
            ++seed_count_;
            if (seed_count_ < period_) {
                return std::nullopt;
            }
            current_ = seed_tr_ / static_cast<double>(period_);
            return current_;
        }

        const double p = static_cast<double>(period_);
        current_ = ((*current_ * (p - 1.0)) + tr) / p;
        return current_;
    }

    [[nodiscard]] std::optional<double> value() const noexcept { return current_; }

    void reset() {
        prev_close_.reset();
        seed_tr_ = 0.0;
        seed_count_ = 0u;
        current_.reset();
    }

private:
    std::size_t period_;
    std::optional<double> prev_close_;
    double seed_tr_ = 0.0;
    std::size_t seed_count_ = 0u;
    std::optional<double> current_;
};

struct AdxValue {
    double adx = 0.0;
    double plus_di = 0.0;
    double minus_di = 0.0;
};

// Average Directional Index (ADX, +DI, -DI) di Wilder
class AdxIndicator {
public:
    explicit AdxIndicator(std::size_t period = 14u)
        : period_(period) {
        if (period_ == 0u) {
            throw std::invalid_argument("AdxIndicator richiede period > 0");
        }
    }

    std::optional<AdxValue> update(double high, double low, double close) {
        if (!has_prev_) {
            prev_high_ = high;
            prev_low_ = low;
            prev_close_ = close;
            has_prev_ = true;
            return std::nullopt;
        }

        const double tr = std::max({
            std::max(0.0, high - low),
            std::abs(high - prev_close_),
            std::abs(low - prev_close_)});
        const double up_move = high - prev_high_;
        const double down_move = prev_low_ - low;
        const double plus_dm = (up_move > down_move && up_move > 0.0) ? up_move : 0.0;
        const double minus_dm = (down_move > up_move && down_move > 0.0) ? down_move : 0.0;

        prev_high_ = high;
        prev_low_ = low;
        prev_close_ = close;

        const double p = static_cast<double>(period_);
        if (!dm_ready_) {
            seed_tr_ += tr;
            seed_plus_dm_ += plus_dm;
            seed_minus_dm_ += minus_dm;
            ++dm_samples_;
            if (dm_samples_ < period_) {
                return std::nullopt;
            }
            sm_tr_ = seed_tr_;
            sm_plus_dm_ = seed_plus_dm_;
            sm_minus_dm_ = seed_minus_dm_;
            dm_ready_ = true;
        } else {
            sm_tr_ = sm_tr_ - (sm_tr_ / p) + tr;
            sm_plus_dm_ = sm_plus_dm_ - (sm_plus_dm_ / p) + plus_dm;
            sm_minus_dm_ = sm_minus_dm_ - (sm_minus_dm_ / p) + minus_dm;
        }

        const double plus_di = (sm_tr_ > 1e-15) ? (100.0 * sm_plus_dm_ / sm_tr_) : 0.0;
        const double minus_di = (sm_tr_ > 1e-15) ? (100.0 * sm_minus_dm_ / sm_tr_) : 0.0;
        const double di_sum = plus_di + minus_di;
        const double dx = (di_sum > 1e-15) ? (100.0 * std::abs(plus_di - minus_di) / di_sum) : 0.0;

        if (!adx_ready_) {
            seed_dx_ += dx;
            ++dx_samples_;
            if (dx_samples_ < period_) {
                return std::nullopt;
            }
            adx_ = seed_dx_ / p;
            adx_ready_ = true;
        } else {
            adx_ = ((adx_ * (p - 1.0)) + dx) / p;
        }

        current_ = AdxValue{adx_, plus_di, minus_di};
        return current_;
    }

    [[nodiscard]] std::optional<AdxValue> value() const noexcept { return current_; }

    void reset() {
        has_prev_ = false;
        dm_ready_ = false;
        adx_ready_ = false;
        seed_tr_ = 0.0;
        seed_plus_dm_ = 0.0;
        seed_minus_dm_ = 0.0;
        dm_samples_ = 0u;
        sm_tr_ = 0.0;
        sm_plus_dm_ = 0.0;
        sm_minus_dm_ = 0.0;
        seed_dx_ = 0.0;
        dx_samples_ = 0u;
        adx_ = 0.0;
        current_.reset();
    }

private:
    std::size_t period_;
    bool has_prev_ = false;
    double prev_high_ = 0.0;
    double prev_low_ = 0.0;
    double prev_close_ = 0.0;

    bool dm_ready_ = false;
    double seed_tr_ = 0.0;
    double seed_plus_dm_ = 0.0;
    double seed_minus_dm_ = 0.0;
    std::size_t dm_samples_ = 0u;
    double sm_tr_ = 0.0;
    double sm_plus_dm_ = 0.0;
    double sm_minus_dm_ = 0.0;

    bool adx_ready_ = false;
    double seed_dx_ = 0.0;
    std::size_t dx_samples_ = 0u;
    double adx_ = 0.0;
    std::optional<AdxValue> current_;
};

// Volume-Weighted Average Price (VWAP) cumulativo di sessione
class VwapIndicator {
public:
    std::optional<double> update(double high, double low, double close, double volume) {
        if (volume <= 0.0 || !std::isfinite(volume)) {
            return current_;
        }
        const double typical = (high + low + close) / 3.0;
        cum_pv_ += typical * volume;
        cum_vol_ += volume;
        if (cum_vol_ > 0.0) {
            current_ = cum_pv_ / cum_vol_;
        }
        return current_;
    }

    [[nodiscard]] std::optional<double> value() const noexcept { return current_; }

    void reset() noexcept {
        cum_pv_ = 0.0;
        cum_vol_ = 0.0;
        current_.reset();
    }

private:
    double cum_pv_ = 0.0;
    double cum_vol_ = 0.0;
    std::optional<double> current_;
};

struct StochasticValue {
    double k = 50.0;
    double d = 50.0;
};

// Oscillatore Stocastico (MODE_SMA, STO_LOWHIGH conforme a iStochastic MT5)
class StochasticIndicator {
public:
    explicit StochasticIndicator(
        std::size_t k_period = 5u,
        std::size_t d_period = 3u,
        std::size_t slowing = 3u)
        : k_period_(k_period),
          d_period_(d_period),
          slowing_(slowing) {
        if (k_period_ == 0u || d_period_ == 0u || slowing_ == 0u) {
            throw std::invalid_argument("StochasticIndicator richiede k_period, d_period e slowing > 0");
        }
    }

    std::optional<StochasticValue> update(double high, double low, double close) {
        highs_.push_back(high);
        lows_.push_back(low);
        if (highs_.size() > k_period_) {
            highs_.pop_front();
            lows_.pop_front();
        }
        if (highs_.size() < k_period_) {
            return std::nullopt;
        }

        const auto [min_it, max_it] = std::minmax_element(lows_.begin(), lows_.end());
        (void)max_it;
        const double ll = *min_it;
        const double hh = *std::max_element(highs_.begin(), highs_.end());

        const double num = close - ll;
        const double den = hh - ll;
        slow_num_.push_back(num);
        slow_den_.push_back(den);
        if (slow_num_.size() > slowing_) {
            slow_num_.pop_front();
            slow_den_.pop_front();
        }
        if (slow_num_.size() < slowing_) {
            return std::nullopt;
        }

        double sum_num = 0.0;
        double sum_den = 0.0;
        for (std::size_t i = 0u; i < slow_num_.size(); ++i) {
            sum_num += slow_num_[i];
            sum_den += slow_den_[i];
        }
        const double k_val = (sum_den > 1e-15)
                                 ? std::clamp((sum_num / sum_den) * 100.0, 0.0, 100.0)
                                 : 50.0;

        d_window_.push_back(k_val);
        if (d_window_.size() > d_period_) {
            d_window_.pop_front();
        }
        if (d_window_.size() < d_period_) {
            return std::nullopt;
        }

        double d_sum = 0.0;
        for (double v : d_window_) {
            d_sum += v;
        }
        const double d_val = d_sum / static_cast<double>(d_window_.size());
        current_ = StochasticValue{k_val, d_val};
        return current_;
    }

    [[nodiscard]] std::optional<StochasticValue> value() const noexcept { return current_; }

    void reset() {
        highs_.clear();
        lows_.clear();
        slow_num_.clear();
        slow_den_.clear();
        d_window_.clear();
        current_.reset();
    }

private:
    std::size_t k_period_;
    std::size_t d_period_;
    std::size_t slowing_;
    std::deque<double> highs_;
    std::deque<double> lows_;
    std::deque<double> slow_num_;
    std::deque<double> slow_den_;
    std::deque<double> d_window_;
    std::optional<StochasticValue> current_;
};

}  // namespace cpp_terminal::market
