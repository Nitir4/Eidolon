#include <tora/transportation/north_west.hpp>
#include <tora/core/number_formatter.hpp>
#include <tora/core/tolerance.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <stdexcept>
#include <utility>

namespace tora::transportation {
namespace {
constexpr std::size_t SizeLimit=100;
constexpr double Epsilon=1e-9;
using Edge=std::pair<std::size_t,std::size_t>;
using Basis=std::map<Edge,double>;
void dimensions(std::size_t m,std::size_t n) {
    if(!m || !n || m>SizeLimit || n>SizeLimit)
        throw std::invalid_argument("Enter 1 to 100 sources and destinations (native size limit).");
}
void finite(double value) {
    if(!std::isfinite(value))throw std::invalid_argument("Transportation cells must contain finite numbers.");
}
Tableau snapshot(const Problem& p,const Basis& basis) {
    const auto m=p.supply.size(),n=p.demand.size();
    Tableau t;
    t.shipments.assign(m,std::vector<std::optional<double>>(n));
    t.reducedCosts.assign(m,std::vector<double>(n));
    t.u.assign(m,std::numeric_limits<double>::quiet_NaN());
    t.v.assign(n,std::numeric_limits<double>::quiet_NaN());
    t.u[0]=0;
    for(std::size_t pass=0;pass<m+n;++pass) {
        for(const auto& [edge,value]:basis) {
            (void)value;const auto [i,j]=edge;
            if(std::isfinite(t.u[i]))t.v[j]=p.costs[i][j]-t.u[i];
            else if(std::isfinite(t.v[j]))t.u[i]=p.costs[i][j]-t.v[j];
        }
    }
    for(double value:t.u)finite(value);
    for(double value:t.v)finite(value);
    for(const auto& [edge,value]:basis) {
        const auto [i,j]=edge;t.shipments[i][j]=value;
        t.objective+=value*p.costs[i][j];
    }
    finite(t.objective);
    for(std::size_t i=0;i<m;++i)for(std::size_t j=0;j<n;++j) {
        t.reducedCosts[i][j]=t.u[i]+t.v[j]-p.costs[i][j];
        finite(t.reducedCosts[i][j]);
    }
    return t;
}
Pivot pivot(const Basis& basis,Edge entering,std::size_t m,std::size_t n) {
    std::vector<std::vector<std::size_t>> graph(m+n);
    for(const auto& [edge,value]:basis) {
        (void)value;const auto [i,j]=edge;
        graph[i].push_back(m+j);graph[m+j].push_back(i);
    }
    const auto start=m+entering.second,goal=entering.first;
    std::vector<std::size_t> parent(m+n,m+n);
    std::queue<std::size_t> queue;queue.push(start);parent[start]=start;
    while(!queue.empty() && parent[goal]==m+n) {
        const auto node=queue.front();queue.pop();
        for(auto other:graph[node])if(parent[other]==m+n) {
            parent[other]=node;queue.push(other);
        }
    }
    if(parent[goal]==m+n)throw std::runtime_error("Transportation basis is disconnected.");
    std::vector<std::size_t> path{goal};
    while(path.back()!=start)path.push_back(parent[path.back()]);
    std::reverse(path.begin(),path.end());
    Pivot result{{entering.first,entering.second},{m,n},{{entering.first,entering.second}}};
    double minimum=std::numeric_limits<double>::infinity();
    for(std::size_t k=0;k+1<path.size();++k) {
        const Edge edge{std::min(path[k],path[k+1]),std::max(path[k],path[k+1])-m};
        result.loop.push_back({edge.first,edge.second});
        if(k%2==0) {
            const double value=basis.at(edge);
            const Edge leaving{result.leaving.source,result.leaving.destination};
            if(value<minimum || (value==minimum && edge<leaving)) {
                minimum=value;result.leaving={edge.first,edge.second};
            }
        }
    }
    return result;
}
}

Problem Problem::blank(std::size_t m,std::size_t n) {
    dimensions(m,n);Problem p;
    p.costs.assign(m,std::vector<double>(n));p.supply.resize(m);p.demand.resize(n);
    p.sourceNames.resize(m);p.destinationNames.resize(n);return p;
}
void validate(const Problem& p) {
    (void)core::NumberFormatter(p.format);
    const auto m=p.supply.size(),n=p.demand.size();dimensions(m,n);
    for(const auto i:p.dummySources)if(i>=m)throw std::invalid_argument("Dummy source index outside model");
    for(const auto j:p.dummyDestinations)if(j>=n)throw std::invalid_argument("Dummy destination index outside model");
    if(p.costs.size()!=m || p.sourceNames.size()!=m || p.destinationNames.size()!=n)
        throw std::invalid_argument("Transportation model dimensions are inconsistent.");
    for(const auto& row:p.costs) {
        if(row.size()!=n)throw std::invalid_argument("Transportation cost row has the wrong size.");
        for(double value:row)finite(value);
    }
    for(const auto& values:{p.supply,p.demand})for(double value:values) {
        finite(value);if(value<0)throw std::invalid_argument("Supply and demand must be nonnegative.");
    }
}
static std::vector<Tableau> solveBalanced(const Problem& p,StartMethod method,
                                        std::vector<AllocationStep>& allocations) {
    if(p.maximize) {
        auto minimized=p;minimized.maximize=false;
        for(auto& row:minimized.costs)for(auto& cost:row)cost=-cost;
        auto trace=solveBalanced(minimized,method,allocations);
        for(auto& step:allocations) {
            step.objective=-step.objective;
            if(method==StartMethod::LeastCost)step.explanation.replace(0,std::string("Select the lowest cost active cell").size(),"Select the highest profit active cell");
        }
        for(auto& table:trace){table.objective=-table.objective;for(auto& x:table.u)x=-x;for(auto& x:table.v)x=-x;for(auto& row:table.reducedCosts)for(auto& x:row)x=-x;}
        return trace;
    }
    if(method!=StartMethod::NorthWest && method!=StartMethod::LeastCost && method!=StartMethod::Vogel)
        throw std::invalid_argument("Unsupported Transportation starting method.");
    validate(p);
    for(const auto& values:{p.supply,p.demand})for(double value:values)
        if(static_cast<double>(static_cast<float>(value))!=value)
            throw std::invalid_argument("This Transportation preview supports exactly representable single-precision quantities. TORA's other fractional-quantity display is still under investigation.");
    const double supply=std::accumulate(p.supply.begin(),p.supply.end(),0.0);
    const double demand=std::accumulate(p.demand.begin(),p.demand.end(),0.0);
    finite(supply);finite(demand);
    if(supply!=demand)throw std::invalid_argument("This Transportation preview requires equal total supply and demand.");
    const auto m=p.supply.size(),n=p.demand.size();
    auto remainingSupply=p.supply,remainingDemand=p.demand;Basis basis;
    double allocatedObjective=0;
    const auto record=[&](Edge edge,double amount,std::vector<std::optional<double>> rows={},
                          std::vector<std::optional<double>> columns={}) {
        allocatedObjective+=amount*p.costs[edge.first][edge.second];finite(allocatedObjective);
        std::string reason=method==StartMethod::NorthWest?"Select the first remaining north-west cell.":
            method==StartMethod::LeastCost?"Select the lowest cost active cell; ties use source then destination order.":
            "Select the largest line penalty, then its lowest cost cell; penalty ties prefer sources in input order.";
        reason+=" Allocate min(remaining supply, remaining demand).";
        if(amount==0)reason+=" Retain this zero basic shipment to connect the basis without adding physical flow.";
        allocations.push_back({{edge.first,edge.second},amount,allocatedObjective,remainingSupply,remainingDemand,
                               std::move(rows),std::move(columns),std::move(reason)});
    };
    if(method==StartMethod::NorthWest) {
        std::size_t i=0,j=0;
        while(i<m && j<n) {
            const double value=std::min(remainingSupply[i],remainingDemand[j]);
            basis[{i,j}]=value;remainingSupply[i]-=value;remainingDemand[j]-=value;
            record({i,j},value);
            // Equal exhaustion moves to the next source first, preserving the
            // observed zero basic shipment in that destination.
            if(remainingSupply[i]==0 && i+1<m)++i;
            else if(remainingDemand[j]==0)++j;
            else ++i;
        }
    } else {
        // Remove exactly one exhausted line at each allocation. Equal
        // exhaustion removes the source first unless it is the last source;
        // keeping the destination active preserves the observed basic zero.
        std::vector<bool> activeSources(m,true),activeDestinations(n,true);
        std::size_t sources=m,destinations=n;
        while(sources && destinations) {
            std::optional<Edge> selected;
            std::vector<std::optional<double>> rowPenalties(m),columnPenalties(n);
            if(method==StartMethod::LeastCost) {
                double best=std::numeric_limits<double>::infinity();
                for(std::size_t r=0;r<m;++r)for(std::size_t c=0;c<n;++c)
                    if(activeSources[r] && activeDestinations[c] && (!selected || p.costs[r][c]<best)) {
                        selected=Edge{r,c};best=p.costs[r][c];
                    }
            } else {
                double bestPenalty=-std::numeric_limits<double>::infinity();
                // Source lines precede destination lines on equal penalties;
                // equal minima retain the first cell in that line.
                const auto consider=[&](bool source,std::size_t line) {
                    double first=std::numeric_limits<double>::infinity(),second=first;
                    std::optional<Edge> cell;
                    std::size_t count=0;
                    for(std::size_t k=0;k<(source?n:m);++k) {
                        if(!(source?activeDestinations[k]:activeSources[k]))continue;
                        const Edge edge=source?Edge{line,k}:Edge{k,line};
                        const double cost=p.costs[edge.first][edge.second];++count;
                        if(!cell || cost<first) {second=first;first=cost;cell=edge;}
                        else if(cost<second)second=cost;
                    }
                    // A singleton's remaining allocation is forced. Its
                    // internal TORA penalty sentinel is not observable.
                    const double penalty=count>1?second-first:0;
                    finite(penalty);
                    (source?rowPenalties:columnPenalties)[line]=penalty;
                    if(cell && (!selected || penalty>bestPenalty)) {selected=cell;bestPenalty=penalty;}
                };
                for(std::size_t r=0;r<m;++r)if(activeSources[r])consider(true,r);
                for(std::size_t c=0;c<n;++c)if(activeDestinations[c])consider(false,c);
            }
            if(!selected)throw std::runtime_error("No active Transportation allocation cell.");
            const auto [r,c]=*selected;
            const double value=std::min(remainingSupply[r],remainingDemand[c]);
            basis[*selected]=value;remainingSupply[r]-=value;remainingDemand[c]-=value;
            record(*selected,value,std::move(rowPenalties),std::move(columnPenalties));
            if(remainingSupply[r]==0 && sources>1) {activeSources[r]=false;--sources;}
            else if(remainingDemand[c]==0) {activeDestinations[c]=false;--destinations;}
            else {activeSources[r]=false;--sources;}
        }
    }
    std::vector<Tableau> history;
    std::set<std::vector<Edge>> visited;
    bool bland=false;
    for(std::size_t iteration=0;iteration<1000;++iteration) {
        std::vector<Edge> identity;for(const auto& entry:basis)identity.push_back(entry.first);
        if(!visited.insert(identity).second) {
            if(bland)throw std::runtime_error("Transportation pivot cycle detected; no optimal result returned.");
            // Preserve captured largest-improvement pivots normally. On a
            // repeated degenerate basis, Bland's ordered rule prevents cycling.
            bland=true;visited.clear();visited.insert(identity);
        }
        history.push_back(snapshot(p,basis));auto& current=history.back();
        std::optional<Edge> entering;double best=Epsilon;
        for(std::size_t r=0;r<m;++r)for(std::size_t c=0;c<n;++c)
            if(!basis.count({r,c}) && current.reducedCosts[r][c]>Epsilon &&
               (bland?!entering:current.reducedCosts[r][c]>best)) {
                best=current.reducedCosts[r][c];entering=Edge{r,c};
            }
        if(!entering)return history;
        current.nextPivot=pivot(basis,*entering,m,n);
        const auto& selected=*current.nextPivot;
        const double amount=basis.at({selected.leaving.source,selected.leaving.destination});
        basis[*entering]=0;
        for(std::size_t k=0;k<selected.loop.size();++k) {
            const auto cell=selected.loop[k];auto& value=basis.at({cell.source,cell.destination});
            value+=(k%2==0?amount:-amount);finite(value);
        }
        basis.erase({selected.leaving.source,selected.leaving.destination});
    }
    throw std::runtime_error("Transportation iteration safety limit reached; no optimal result returned.");
}
Solution solveDetailed(const Problem& input,StartMethod method) {
    validate(input);
    Solution result;result.problem=input;
    auto& p=result.problem;
    const double supply=std::accumulate(p.supply.begin(),p.supply.end(),0.0);
    const double demand=std::accumulate(p.demand.begin(),p.demand.end(),0.0);
    finite(supply);finite(demand);
    if(supply>demand) {
        dimensions(p.supply.size(),p.demand.size()+1);
        p.dummyDestinations.push_back(p.demand.size());p.demand.push_back(supply-demand);
        p.destinationNames.push_back("Dummy (unused supply)");
        for(auto& row:p.costs)row.push_back(0);
        result.balancing="Supply exceeds demand by "+quantity(supply-demand)+
            ". Added a zero-cost dummy destination; its shipments represent unused supply.";
    } else if(demand>supply) {
        dimensions(p.supply.size()+1,p.demand.size());
        p.dummySources.push_back(p.supply.size());p.supply.push_back(demand-supply);
        p.sourceNames.push_back("Dummy (unmet demand)");p.costs.emplace_back(p.demand.size(),0);
        result.balancing="Demand exceeds supply by "+quantity(demand-supply)+
            ". Added a zero-cost dummy source; its shipments represent unmet demand.";
    }
    result.tableaux=solveBalanced(p,method,result.allocations);
    return result;
}
std::vector<Tableau> solve(const Problem& p,StartMethod method) {return solveDetailed(p,method).tableaux;}
std::vector<Tableau> solveNorthWest(const Problem& p) { return solve(p,StartMethod::NorthWest); }
std::vector<Tableau> solveLeastCost(const Problem& p) { return solve(p,StartMethod::LeastCost); }
std::vector<Tableau> solveVogel(const Problem& p) { return solve(p,StartMethod::Vogel); }

std::optional<std::vector<std::vector<double>>> alternativePlan(const Problem& p,const Tableau& terminal) {
    const auto m=p.supply.size(),n=p.demand.size(),vertices=m+n;
    const core::Tolerance tightTolerance(0,8*std::numeric_limits<double>::epsilon());
    const auto tight=[&](std::size_t row,std::size_t col) {
        return tightTolerance.equal(p.costs[row][col],terminal.u[row]+terminal.v[col]);
    };
    std::vector<std::vector<std::size_t>> graph(vertices);
    for(std::size_t i=0;i<m;++i) {
        for(std::size_t j=0;j<n;++j) {
            if(tight(i,j))graph[i].push_back(m+j);
            if(terminal.shipments[i][j].value_or(0)>0)graph[m+j].push_back(i);
        }
    }
    // An optimal basic plan has no cycle of positive cells. A different
    // plan must increase a zero cell and can only decrease positive cells.
    for(std::size_t j=0;j<n;++j) {
        const auto start=m+j;
        std::vector<std::size_t> parent(vertices,vertices),visited{start};
        parent[start]=start;
        for(std::size_t k=0;k<visited.size();++k) {
            for(auto next:graph[visited[k]]) {
                if(parent[next]!=vertices)continue;
                parent[next]=visited[k];
                visited.push_back(next);
            }
        }
        for(std::size_t i=0;i<m;++i) {
            if(parent[i]==vertices || terminal.shipments[i][j].value_or(0)>0 || !tight(i,j))continue;
            struct Change {std::size_t row,col;bool increase;};
            std::vector<Change> cycle{{i,j,true}};
            double amount=std::numeric_limits<double>::infinity();
            long double costChange=p.costs[i][j];
            for(auto vertex=i;vertex!=start;vertex=parent[vertex]) {
                const auto before=parent[vertex];
                const bool increase=before<m;
                const auto row=increase?before:vertex,col=(increase?vertex:before)-m;
                cycle.push_back({row,col,increase});
                if(increase)costChange+=p.costs[row][col];
                else {
                    costChange-=p.costs[row][col];
                    amount=std::min(amount,*terminal.shipments[row][col]);
                }
            }
            if(costChange!=0 || !std::isfinite(amount) || amount<=0)continue;
            std::vector<std::vector<double>> plan(m,std::vector<double>(n));
            for(std::size_t row=0;row<m;++row)
                for(std::size_t col=0;col<n;++col)plan[row][col]=terminal.shipments[row][col].value_or(0);
            bool representable=true;
            for(const auto& cell:cycle) {
                auto& shipped=plan[cell.row][cell.col];
                const auto delta=cell.increase?amount:-amount;
                const auto after=shipped+delta;
                if(!tightTolerance.equal(after-shipped,delta) || !std::isfinite(after*p.costs[cell.row][cell.col])) {
                    representable=false;
                    break;
                }
                shipped=after;
            }
            if(representable)return plan;
        }
    }
    return {};
}

std::string quantity(double value) {
    finite(value);if(value==0)return "0";
    char buffer[128];const auto result=std::to_chars(buffer,buffer+sizeof(buffer),value);
    if(result.ec!=std::errc{})throw std::runtime_error("Cannot format shipment.");
    return {buffer,result.ptr};
}
LoopRole loopRole(const Tableau& t,Cell cell) {
    if(!t.nextPivot || cell.source>=t.shipments.size() || cell.destination>=t.shipments[cell.source].size())return LoopRole::None;
    const auto same=[cell](Cell other) {return cell.source==other.source && cell.destination==other.destination;};
    if(same(t.nextPivot->entering))return LoopRole::Entering;
    if(same(t.nextPivot->leaving))return LoopRole::Leaving;
    return std::any_of(t.nextPivot->loop.begin(),t.nextPivot->loop.end(),same)?LoopRole::Other:LoopRole::None;
}
Tableau initializeMultipliers(const Problem& p,const Tableau& t,MultiplierAnchor anchor) {
    validate(p);
    const auto m=p.supply.size(),n=p.demand.size();
    if ((anchor.axis!=MultiplierAxis::Source && anchor.axis!=MultiplierAxis::Destination) ||
        anchor.index>=(anchor.axis==MultiplierAxis::Source?m:n))
        throw std::invalid_argument("Select a valid source or destination multiplier.");
    if(t.shipments.size()!=m)throw std::invalid_argument("Multiplier basis has incorrect dimensions.");
    std::vector<std::vector<std::pair<std::size_t,double>>> graph(m+n);
    std::size_t edges=0;
    for(std::size_t i=0;i<m;++i) {
        if(t.shipments[i].size()!=n)throw std::invalid_argument("Multiplier basis has incorrect dimensions.");
        for(std::size_t j=0;j<n;++j)if(t.shipments[i][j]) {
            finite(*t.shipments[i][j]);++edges;
            graph[i].push_back({m+j,p.costs[i][j]});graph[m+j].push_back({i,p.costs[i][j]});
        }
    }
    if(edges!=m+n-1)throw std::invalid_argument("Multiplier basis must be a connected tree.");
    std::vector<double> values(m+n,std::numeric_limits<double>::quiet_NaN());
    const auto root=anchor.axis==MultiplierAxis::Source?anchor.index:m+anchor.index;
    values[root]=0;
    std::queue<std::size_t> pending;pending.push(root);std::size_t visited=0;
    while(!pending.empty()) {
        const auto current=pending.front();pending.pop();++visited;
        for(const auto& [other,cost]:graph[current])if(!std::isfinite(values[other])) {
            values[other]=cost-values[current];finite(values[other]);pending.push(other);
        }
    }
    if(visited!=m+n)throw std::invalid_argument("Multiplier basis must be a connected tree.");
    auto result=t;
    result.u.assign(values.begin(),values.begin()+static_cast<std::ptrdiff_t>(m));
    result.v.assign(values.begin()+static_cast<std::ptrdiff_t>(m),values.end());
    return result;
}
Display display(const Problem& p,const Tableau& t,std::size_t iteration,bool shortMultipliers) {
    const core::NumberFormatter formatter(p.format);
    const auto multiplier=[&](double value) {return shortMultipliers?quantity(value):formatter.format(value);};
    Display result;result.label="Iter"+std::to_string(iteration);result.objective=formatter.format(t.objective);
    for(std::size_t i=0;i<p.supply.size();++i) {
        result.costs.emplace_back();result.shipments.emplace_back();result.reducedCosts.emplace_back();
        result.u.push_back("u"+std::to_string(i+1)+"="+multiplier(t.u.at(i)));
        result.supply.push_back(quantity(p.supply[i]));
        for(std::size_t j=0;j<p.demand.size();++j) {
            result.costs.back().push_back(formatter.format(p.costs[i][j]));
            const auto q=t.shipments.at(i).at(j);
            result.shipments.back().push_back(q?quantity(*q):"");
            result.reducedCosts.back().push_back(formatter.format(t.reducedCosts.at(i).at(j)));
        }
    }
    for(std::size_t j=0;j<p.demand.size();++j) {
        result.v.push_back("v"+std::to_string(j+1)+"="+multiplier(t.v.at(j)));
        result.demand.push_back(quantity(p.demand[j]));
    }
    return result;
}
} // namespace tora::transportation
