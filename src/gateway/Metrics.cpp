#include "Metrics.h"
#include <sstream>
void Metrics::record(int status,bool drained,double seconds){
    ++finished;if(!drained)++aborted;if(status>=100&&status<=599)++statuses[status];if(status==429)++limited;if(status==504)++timeouts;
    durationSum+=seconds;for(size_t i=0;i<bounds.size();++i)if(seconds<=bounds[i])++buckets[i];
}
std::string Metrics::render(size_t connections,size_t sessions,const std::unordered_map<std::string,UpstreamCluster>& clusters)const{
    std::ostringstream o;
    o<<"# TYPE gateway_requests_total counter\ngateway_requests_total "<<requests<<"\n# TYPE gateway_finished_total counter\ngateway_finished_total "<<finished<<"\n# TYPE gateway_aborted_total counter\ngateway_aborted_total "<<aborted<<"\n# TYPE gateway_rate_limited_total counter\ngateway_rate_limited_total "<<limited<<"\n# TYPE gateway_upstream_timeouts_total counter\ngateway_upstream_timeouts_total "<<timeouts<<"\n# TYPE gateway_responses_total counter\n";
    for(auto [status,n]:statuses)o<<"gateway_responses_total{status=\""<<status<<"\"} "<<n<<'\n';
    o<<"# TYPE gateway_backpressure_pauses_total counter\ngateway_backpressure_pauses_total "<<backpressurePauses<<"\n# TYPE gateway_peak_pending_output_bytes gauge\ngateway_peak_pending_output_bytes "<<peakPending<<'\n';
    o<<"# TYPE gateway_connections_rejected_total counter\ngateway_connections_rejected_total "<<connectionRejected<<"\n# TYPE gateway_active_connections gauge\ngateway_active_connections "<<connections<<"\n# TYPE gateway_active_sessions gauge\ngateway_active_sessions "<<sessions<<"\n# TYPE gateway_upstream_healthy gauge\n";
    for(const auto& [name,c]:clusters)for(const auto& e:c.endpoints())o<<"gateway_upstream_healthy{cluster=\""<<name<<"\",endpoint=\""<<e.ip<<":"<<e.port<<"\"} "<<(e.available()?1:0)<<'\n';
    o<<"# TYPE gateway_request_duration_seconds histogram\n";for(size_t i=0;i<bounds.size();++i)o<<"gateway_request_duration_seconds_bucket{le=\""<<bounds[i]<<"\"} "<<buckets[i]<<'\n';
    o<<"gateway_request_duration_seconds_bucket{le=\"+Inf\"} "<<finished<<"\ngateway_request_duration_seconds_count "<<finished<<"\ngateway_request_duration_seconds_sum "<<durationSum<<'\n';return o.str();
}
