#include <tora/games/games.hpp>
#include <tora/equations/equations.hpp>
#include <tora/lp/final_solution.hpp>
#include <algorithm>
#include <numeric>

namespace tora::games {
namespace {
using Probabilities=std::vector<core::Scalar>;

Probabilities alternativeStrategy(const core::Matrix& gain,const Probabilities& current,
    const Probabilities& opponent,core::Scalar value,const core::Tolerance& tolerance) {
    const auto count=gain.rows(),opponentCount=gain.columns();
    const auto guarantees=[&](const Probabilities& weights) {
        Probabilities result(opponentCount);
        for(std::size_t i=0;i<count;++i)
            for(std::size_t j=0;j<opponentCount;++j)result[j]+=weights[i]*gain(i,j);
        return result;
    };
    const auto certify=[&](Probabilities weights) -> Probabilities {
        for(auto& weight:weights) {
            if(!std::isfinite(weight) || tolerance.less(weight,0))return {};
            weight=std::max(core::Scalar(0),weight);
        }
        const auto total=std::accumulate(weights.begin(),weights.end(),0.0);
        if(!tolerance.equal(total,1))return {};
        for(auto& weight:weights)weight/=total;
        if(std::equal(weights.begin(),weights.end(),current.begin(),
            [&](auto left,auto right){return tolerance.equal(left,right);}))return {};
        const auto payoffs=guarantees(weights);
        if(tolerance.less(*std::min_element(payoffs.begin(),payoffs.end()),value))return {};
        return weights;
    };

    const auto baseline=guarantees(current);
    const auto reference=static_cast<std::size_t>(std::max_element(opponent.begin(),opponent.end())-opponent.begin());
    std::vector<std::size_t> eligible,support,active;
    for(std::size_t i=0;i<count;++i) {
        core::Scalar weighted=0;
        for(std::size_t j=0;j<opponentCount;++j)weighted+=gain(i,j)*opponent[j];
        if(current[i]>0) support.push_back(i);
        if(current[i]>0 || tolerance.equal(weighted,value))eligible.push_back(i);
    }
    if(eligible.size()<2)return {};
    for(std::size_t j=0;j<opponentCount;++j)
        if(j!=reference && tolerance.equal(baseline[j],value))active.push_back(j);

    // Directions that preserve the current support and all tight payoffs
    // can be read from the nullspace. The omitted payoff is implied by
    // complementary slackness against the opponent's positive reference.
    if(support.size()>1) {
        core::Matrix equations(active.size()+1,support.size());
        for(std::size_t k=0;k<support.size();++k) {
            equations(0,k)=1;
            for(std::size_t i=0;i<active.size();++i)equations(i+1,k)=gain(support[k],active[i]);
        }
        const auto directions=tora::equations::solve(equations,Probabilities(equations.rows())).nullspace;
        for(const auto& direction:directions)for(auto sign:{1,-1}) {
            Probabilities delta(count);
            core::Scalar step=1;
            for(std::size_t k=0;k<support.size();++k) {
                const auto i=support[k];delta[i]=sign*direction[k];
                if(delta[i]<0)step=std::min(step,current[i]/-delta[i]);
            }
            const auto change=guarantees(delta);
            for(std::size_t j=0;j<opponentCount;++j)
                if(tolerance.less(change[j],0))step=std::min(step,std::max(0.0,baseline[j]-value)/-change[j]);
            auto candidate=current;
            for(std::size_t i=0;i<count;++i)candidate[i]+=step*delta[i];
            if(auto verified=certify(std::move(candidate));!verified.empty())return verified;
        }
    }

    // Otherwise seek a point that releases a tight inequality or uses a
    // previously unused strategy. All of those slacks are nonnegative, so a
    // single objective maximizing their sum suffices.
    auto problem=lp::LpProblem::blank(eligible.size(),opponentCount);
    auto& normalize=problem.constraints.back();
    normalize.coefficients.assign(eligible.size(),1);
    normalize.relation=lp::Relation::Equal;
    normalize.rhs=1;
    for(std::size_t k=0;k<eligible.size();++k) {
        const auto i=eligible[k];
        problem.objective[k]=current[i]==0?1:0;
        for(auto j:active)if(!tolerance.less(0,opponent[j]))problem.objective[k]+=gain(i,j);
    }
    if(std::all_of(problem.objective.begin(),problem.objective.end(),
        [&](auto x){return tolerance.equal(x,problem.objective.front());}))return {};
    for(std::size_t j=0,row=0;j<opponentCount;++j) {
        if(j==reference)continue;
        auto& constraint=problem.constraints[row++];
        constraint.relation=tolerance.less(0,opponent[j])?lp::Relation::Equal:lp::Relation::GreaterEqual;
        constraint.rhs=value;
        for(std::size_t k=0;k<eligible.size();++k)constraint.coefficients[k]=gain(eligible[k],j);
    }
    const lp::FinalSolutionSession solution(std::move(problem));
    if(solution.values().empty())return {};
    Probabilities candidate(count);
    for(std::size_t k=0;k<eligible.size();++k)candidate[eligible[k]]=solution.values()[k];
    return certify(std::move(candidate));
}
}

AlternativeStrategies findAlternativeStrategies(const core::Matrix& payoff,const Result& equilibrium,
    const core::Tolerance& tolerance) {
    const auto m=payoff.rows(),n=payoff.columns();
    if(!m || !n || m>100 || n>100 || equilibrium.rowStrategy.size()!=m || equilibrium.columnStrategy.size()!=n ||
        !std::isfinite(equilibrium.value))
        throw std::invalid_argument("A solved game is required to find alternative strategies");
    core::Scalar scale=0;
    for(auto value:payoff.data()) {
        if(!std::isfinite(value))throw std::invalid_argument("Game payoffs must be finite");
        scale=std::max(scale,std::abs(value));
    }
    if(scale==0)scale=1;
    core::Matrix rowGain(m,n),columnGain(n,m);
    for(std::size_t i=0;i<m;++i)for(std::size_t j=0;j<n;++j) {
        rowGain(i,j)=payoff(i,j)/scale;
        columnGain(j,i)=-rowGain(i,j);
    }
    const auto value=equilibrium.value/scale;
    return {alternativeStrategy(rowGain,equilibrium.rowStrategy,equilibrium.columnStrategy,value,tolerance),
            alternativeStrategy(columnGain,equilibrium.columnStrategy,equilibrium.rowStrategy,-value,tolerance)};
}
}
